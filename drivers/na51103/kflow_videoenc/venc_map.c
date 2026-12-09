// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_videoenc: em job properties and the H.26x parameter set in,
 * kdrv settings out; kdrv results in, em properties out. The mapping
 * follows what the vendor's kflow_videoenc does (see README.md).
 */
#ifdef HOST_TEST
#include <stddef.h>
#define div_u64(a, b)	((a) / (b))
#else
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/build_bug.h>
#include <linux/math64.h>
#endif

#include "venc_map.h"
#include <nvt_abi.h>

#ifdef HOST_TEST
#define VENC_ASSERT(c, m)	_Static_assert(c, m)
#else
#define VENC_ASSERT(c, m)	static_assert(c, m)
#endif

/* kflow_videoenc_h26x.h pins the set's size and offsets for both widths */
VENC_ASSERT(offsetof(h26x_param_set, rate_control) == 92, "rate control at 92");
VENC_ASSERT(sizeof(struct venc_rc_cbr) <= sizeof(((VG_H26XENC_RATE_CONTROL *)0)->rc_param),
	    "CBR fits");
VENC_ASSERT(sizeof(struct venc_rc_evbr) == 76, "EVBR fills the 76 bytes");
VENC_ASSERT(sizeof(struct venc_rc_vbr) == 60, "VBR is 60 bytes");
VENC_ASSERT(sizeof(struct venc_rc_cbr) == 56, "CBR is 56 bytes");
VENC_ASSERT(offsetof(struct venc_rc_vbr, change_pos) == 28, "change_pos at 28");

/* ---- H.26x ---- */

void venc_h26x_parse_props(struct venc_h26x_cfg *cfg, const struct video_property_t *p,
			   unsigned int max)
{
	struct venc_h26x_in *in = &cfg->in;
	unsigned int hi_lo[2] = { 0, 0 };	/* [0] low, [1] high */
	unsigned int i;

	in->force_idr = 0;

	for (i = 0; p && i < max && p[i].id; i++) {
		unsigned int v = p[i].value;

		switch (p[i].id) {
		case VENC_PROP_SRC_FMT:
			if (in->src_fmt != v)
				cfg->changed |= VENC_CHG_SRC;
			in->src_fmt = v;
			break;
		case VENC_PROP_SRC_DIM:
			if (in->src_dim != v)
				cfg->changed |= VENC_CHG_SRC;
			in->src_dim = v;
			break;
		case VENC_PROP_SRC_FRM_RATE:
			if (in->src_frm_rate != v)
				cfg->changed |= VENC_CHG_PARAM;
			in->src_frm_rate = v;
			break;
		case VENC_PROP_FPS_RATIO:
			if (in->fps_ratio != v)
				cfg->changed |= VENC_CHG_PARAM;
			in->fps_ratio = v;
			break;
		case VENC_PROP_H26X_PARAM:
			hi_lo[0] = v;
			break;
		case VENC_PROP_H26X_PARAM_HI:
			hi_lo[1] = v;
			break;
		case VENC_PROP_SLICE_TYPE:
			in->force_idr = v == 2;
			break;
		}
	}
	/*
	 * The aarch64 vendor module (0x01001900) takes the set's address
	 * from 0x810 and 0x811 as low and high words; em's property values
	 * are 32 bits in both builds. In AArch64 a kernel address never has
	 * a zero high word: without 0x811 the set is taken as not given
	 * (the job fails, or the last set is kept) rather than followed.
	 */
	if (NVT_ABI_64 && !hi_lo[1])
		hi_lo[0] = 0;
	in->param_addr = (uintptr_t)(((unsigned long long)hi_lo[1] << 32) | hi_lo[0]);
}

/* 0, or -1 with *why saying what is wrong */
int venc_h26x_check(const struct venc_h26x_cfg *cfg, const h26x_param_set *ps,
		    const char **why)
{
	unsigned int w = cfg->in.src_dim >> 16, h = cfg->in.src_dim & 0xffff;

	if (!ps) {
		*why = "no parameter set";
		return -1;
	}
	if (ps->ver != VIDEOENC_PARAM_H_VER) {
		*why = "parameter set version";
		return -1;
	}
	if (ps->codec_type != VG_CODEC_TYPE_H264 && ps->codec_type != VG_CODEC_TYPE_H265) {
		*why = "codec type";
		return -1;
	}
	if (cfg->in.src_fmt != VENC_FMT_YUV420 && cfg->in.src_fmt != VENC_FMT_YUV420_SCE) {
		*why = "source format";
		return -1;
	}
	if (!w || !h) {
		*why = "source size";
		return -1;
	}
	return 0;
}

/*
 * Take a job's parameter set: returns the update_mask bits that need
 * applying (all of them when the source changed or nothing was applied
 * yet), 0 when nothing changed. As the vendor, a new param_ver with
 * identical contents applies nothing.
 */
unsigned int venc_h26x_update(struct venc_h26x_cfg *cfg, const h26x_param_set *ps)
{
	unsigned int mask;

	if (!cfg->have_ps || (cfg->changed & VENC_CHG_SRC)) {
		mask = 0xffffffff;
	} else if (ps->param_ver == cfg->ps.param_ver) {
		mask = (cfg->changed & VENC_CHG_PARAM) ? H26X_UPD_RATE_CONTROL : 0;
	} else if (!memcmp(ps, &cfg->ps, offsetof(h26x_param_set, param_ver))) {
		mask = (cfg->changed & VENC_CHG_PARAM) ? H26X_UPD_RATE_CONTROL : 0;
	} else {
		mask = ps->update_mask;
		if (cfg->changed & VENC_CHG_PARAM)
			mask |= H26X_UPD_RATE_CONTROL;
	}
	memcpy(&cfg->ps, ps, sizeof(*ps));
	cfg->have_ps = 1;
	cfg->changed = 0;

	if (mask & H26X_UPD_ENC_BUF_PARAM) {
		unsigned int w = cfg->in.src_dim >> 16, h = cfg->in.src_dim & 0xffff;
		const VG_ENC_BUF_PARAM *b = &ps->enc_buf_param;

		/*
		 * As the vendor, the line offsets and the chroma offset are
		 * enc_buf_param's. Left 0 they are the buffer's own: a line
		 * of the width, or for a YUV420 SCE buffer a compressed line
		 * (3 bytes for every 4 pixels of the width rounded up to 32,
		 * then up to 16: HDAL's FORMAT_SIZE_YUV420_SCE, 720 for 960
		 * pixels), the chroma that many lines down.
		 */
		cfg->y_lofs = b->source_y_line_offset ? b->source_y_line_offset :
			      cfg->in.src_fmt == VENC_FMT_YUV420_SCE ? venc_sce_lofs(w) : w;
		cfg->c_lofs = b->source_c_line_offset ? b->source_c_line_offset : cfg->y_lofs;
		cfg->c_ofs = b->source_chroma_offset ? b->source_chroma_offset : cfg->y_lofs * h;
	}
	return mask;
}

/* frames per second x 1000 from a base / incr pair, or the source's rate */
static unsigned int fps1000(unsigned int base, unsigned int incr, unsigned int src_rate)
{
	if (base && incr)
		return (unsigned int)div_u64((unsigned long long)base * 1000, incr);
	if (src_rate)
		return src_rate * 1000;
	return 30000;
}

static const VG_H26XENC_RATE_CONTROL *rc_block(const h26x_param_set *ps)
{
	return &ps->rate_control;
}

int venc_h26x_init(struct venc_h26x_cfg *cfg, KDRV_VDOENC_INIT *init)
{
	const h26x_param_set *ps = &cfg->ps;
	const VG_H26XENC_FEATURE *f = &ps->enc_feature;
	const VG_H26XENC_RATE_CONTROL *rc = rc_block(ps);
	const struct venc_rc_common *c = (const void *)&rc->rc_param;
	const struct venc_rc_fixqp *fq = (const void *)&rc->rc_param;
	int h264 = ps->codec_type == VG_CODEC_TYPE_H264;

	memset(init, 0, sizeof(*init));
	init->codec_type = h264 ? VDOENC_TYPE_H264 : VDOENC_TYPE_H265;
	init->width = cfg->in.src_dim >> 16;
	init->height = cfg->in.src_dim & 0xffff;

	switch (rc->rc_mode) {
	case VENC_RC_CBR:
	case VENC_RC_VBR:
	case VENC_RC_EVBR:
		init->frame_rate = fps1000(c->frame_rate_base, c->frame_rate_incr,
					   cfg->in.src_frm_rate);
		init->byte_rate = c->bitrate / 8;
		init->init_i_qp = c->init_i_qp;
		init->min_i_qp = c->min_i_qp;
		init->max_i_qp = c->max_i_qp;
		init->init_p_qp = c->init_p_qp;
		init->min_p_qp = c->min_p_qp;
		init->max_p_qp = c->max_p_qp;
		init->static_time = c->static_time;
		init->ip_weight = c->ip_weight;
		break;
	case VENC_RC_FIXQP:
		init->frame_rate = fps1000(fq->frame_rate_base, fq->frame_rate_incr,
					   cfg->in.src_frm_rate);
		init->byte_rate = 0x40000;	/* as the vendor */
		init->init_i_qp = fq->fix_i_qp;
		init->min_i_qp = 1;
		init->max_i_qp = 51;
		init->init_p_qp = fq->fix_p_qp;
		init->min_p_qp = 1;
		init->max_p_qp = 51;
		break;
	default:
		return -1;
	}
	cfg->frame_rate = init->frame_rate;
	init->gop = f->gop_num;
	cfg->gop = f->gop_num;
	init->e_svc = (KDRV_VDOENC_SVC)f->svc_layer;
	init->ltr_interval = f->ltr_interval;
	init->ltr_pre_ref = f->ltr_pre_ref;
	init->rotate = f->rotate;
	if (!h264)
		init->e_profile = KDRV_VDOENC_PROFILE_MAIN;
	else if (f->profile == 66)
		init->e_profile = KDRV_VDOENC_PROFILE_BASELINE;
	else if (f->profile == 77)
		init->e_profile = KDRV_VDOENC_PROFILE_MAIN;
	else
		init->e_profile = KDRV_VDOENC_PROFILE_HIGH;
	init->e_entropy = (!h264 || f->entropy_mode) ? KDRV_VDOENC_CABAC : KDRV_VDOENC_CAVLC;
	if (h264 && init->e_profile == KDRV_VDOENC_PROFILE_BASELINE)
		init->e_entropy = KDRV_VDOENC_CAVLC;	/* baseline has no CABAC */
	init->level_idc = (UINT8)f->level_idc;
	init->gray_en = f->gray_en;
	init->chrm_qp_idx = f->chrm_qp_idx;
	init->sec_chrm_qp_idx = f->sec_chrm_qp_idx;
	init->sar_width = ps->vui.sar_width;
	init->sar_height = ps->vui.sar_height;
	if (ps->update_mask & H26X_UPD_DEBLOCK) {
		init->disable_db = ps->deblock.dis_ilf_idc;
		init->db_alpha = ps->deblock.db_alpha;
		init->db_beta = ps->deblock.db_beta;
	}
	if (ps->update_mask & H26X_UPD_VUI) {
		init->bVUIEn = ps->vui.vui_en;
		init->matrix_coef = ps->vui.matrix_coef;
		init->transfer_characteristics = ps->vui.transfer_characteristics;
		init->colour_primaries = ps->vui.colour_primaries;
		init->video_format = ps->vui.video_format;
		init->color_range = ps->vui.color_range;
		init->time_present_flag = ps->vui.timing_present_flag;
	}
	init->sao_en = 1;
	init->sao_luma_flag = 1;
	init->sao_chroma_flag = 1;
	return 0;
}

/* the rate control set call for the parameter set's mode */
int venc_h26x_rc(const struct venc_h26x_cfg *cfg, KDRV_VDOENC_SET_PARAM_ID *id,
		 void *buf, unsigned int size)
{
	const VG_H26XENC_RATE_CONTROL *rc = rc_block(&cfg->ps);
	const struct venc_rc_common *c = (const void *)&rc->rc_param;
	unsigned int fr = fps1000(c->frame_rate_base, c->frame_rate_incr, cfg->in.src_frm_rate);

	switch (rc->rc_mode) {
	case VENC_RC_CBR: {
		const struct venc_rc_cbr *x = (const void *)&rc->rc_param;
		KDRV_VDOENC_CBR *k = buf;

		if (size < sizeof(*k))
			return -1;
		memset(k, 0, sizeof(*k));
		*id = VDOENC_SET_CBR;
		k->enable = 1;
		k->static_time = c->static_time;
		k->byte_rate = c->bitrate / 8;
		k->frame_rate = fr;
		k->gop = cfg->gop;
		k->init_i_qp = c->init_i_qp;
		k->min_i_qp = c->min_i_qp;
		k->max_i_qp = c->max_i_qp;
		k->init_p_qp = c->init_p_qp;
		k->min_p_qp = c->min_p_qp;
		k->max_p_qp = c->max_p_qp;
		k->ip_weight = c->ip_weight;
		k->key_p_period = x->key_p_period;
		k->kp_weight = x->kp_weight;
		k->p2_weight = x->p2_weight;
		k->p3_weight = x->p3_weight;
		k->lt_weight = x->lt_weight;
		k->motion_aq_st = x->motion_aq_str;
		k->max_frame_size = x->max_frame_size;
		return 0;
	}
	case VENC_RC_VBR: {
		const struct venc_rc_vbr *v = (const void *)&rc->rc_param;
		KDRV_VDOENC_VBR *k = buf;

		if (size < sizeof(*k))
			return -1;
		memset(k, 0, sizeof(*k));
		*id = VDOENC_SET_VBR;
		k->enable = 1;
		k->static_time = c->static_time;
		k->byte_rate = c->bitrate / 8;
		k->frame_rate = fr;
		k->gop = cfg->gop;
		k->init_i_qp = c->init_i_qp;
		k->min_i_qp = c->min_i_qp;
		k->max_i_qp = c->max_i_qp;
		k->init_p_qp = c->init_p_qp;
		k->min_p_qp = c->min_p_qp;
		k->max_p_qp = c->max_p_qp;
		k->ip_weight = c->ip_weight;
		k->change_pos = v->change_pos;
		k->key_p_period = v->key_p_period;
		k->kp_weight = v->kp_weight;
		k->p2_weight = v->p2_weight;
		k->p3_weight = v->p3_weight;
		k->lt_weight = v->lt_weight;
		k->motion_aq_st = v->motion_aq_str;
		k->max_frame_size = v->max_frame_size;
		return 0;
	}
	case VENC_RC_FIXQP: {
		const struct venc_rc_fixqp *f = (const void *)&rc->rc_param;
		KDRV_VDOENC_FIXQP *k = buf;

		if (size < sizeof(*k))
			return -1;
		memset(k, 0, sizeof(*k));
		*id = VDOENC_SET_FIXQP;
		k->enable = 1;
		k->fix_i_qp = f->fix_i_qp;
		k->fix_p_qp = f->fix_p_qp;
		k->frame_rate = fps1000(f->frame_rate_base, f->frame_rate_incr,
					cfg->in.src_frm_rate);
		return 0;
	}
	case VENC_RC_EVBR: {
		const struct venc_rc_evbr *e = (const void *)&rc->rc_param;
		KDRV_VDOENC_EVBR *k = buf;

		if (size < sizeof(*k))
			return -1;
		memset(k, 0, sizeof(*k));
		*id = VDOENC_SET_EVBR;
		k->enable = 1;
		k->static_time = c->static_time;
		k->byte_rate = c->bitrate / 8;
		k->frame_rate = fr;
		k->gop = cfg->gop;
		k->key_p_period = e->key_p_period;
		k->init_i_qp = c->init_i_qp;
		k->min_i_qp = c->min_i_qp;
		k->max_i_qp = c->max_i_qp;
		k->init_p_qp = c->init_p_qp;
		k->min_p_qp = c->min_p_qp;
		k->max_p_qp = c->max_p_qp;
		k->ip_weight = c->ip_weight;
		k->kp_weight = e->kp_weight;
		k->motion_aq_st = e->motion_aq_str;
		k->still_frm_cnd = e->still_frame_cnd;
		k->motion_ratio_thd = e->motion_ratio_thd;
		k->i_psnr_cnd = e->still_i_qp;
		k->p_psnr_cnd = e->still_p_qp;
		k->kp_psnr_cnd = e->still_kp_qp;
		k->p2_weight = e->p2_weight;
		k->p3_weight = e->p3_weight;
		k->lt_weight = e->lt_weight;
		k->max_frame_size = e->max_frame_size;
		return 0;
	}
	}
	return -1;
}

void venc_h26x_row_rc(const h26x_param_set *ps, KDRV_VDOENC_ROW_RC *r)
{
	const VG_H26XENC_ROW_RC *s = &ps->row_rc;

	memset(r, 0, sizeof(*r));
	r->enable = s->enable;
	r->i_qp_range = s->i_qp_range;
	r->i_qp_step = s->i_qp_step;
	r->p_qp_range = s->p_qp_range;
	r->p_qp_step = s->p_qp_step;
	r->min_i_qp = s->min_i_qp;
	r->max_i_qp = s->max_i_qp;
	r->min_p_qp = s->min_p_qp;
	r->max_p_qp = s->max_p_qp;
}

void venc_h26x_aq(const h26x_param_set *ps, KDRV_VDOENC_AQ *a)
{
	const VG_H26XENC_AQ *s = &ps->aq;
	int i;

	memset(a, 0, sizeof(*a));
	a->enable = s->enable;
	a->i_str = s->i_str;
	a->p_str = s->p_str;
	a->max_delta_qp = (INT8)s->max_delta_qp;
	a->min_delta_qp = (INT8)s->min_delta_qp;
	a->depth = s->depth;
	for (i = 0; i < KDRV_H26XENC_AQ_MAP_TABLE_NUM; i++)
		a->thd_table[i] = s->thd_table[i];
}

void venc_h26x_roi(const h26x_param_set *ps, KDRV_VDOENC_ROI *r)
{
	int i;

	memset(r, 0, sizeof(*r));
	for (i = 0; i < VG_H26XENC_ROI_WIN_COUNT; i++) {
		const VG_H26XENC_ROI_WIN *s = &ps->roi.st_roi[i];

		r->st_roi[i].enable = s->enable;
		r->st_roi[i].coord_X = s->coord_x;
		r->st_roi[i].coord_Y = s->coord_y;
		r->st_roi[i].width = s->width;
		r->st_roi[i].height = s->height;
		r->st_roi[i].qp = s->qp;
		r->st_roi[i].qp_mode = s->mode;
	}
}

void venc_h26x_frame(const struct venc_h26x_cfg *cfg, const struct video_entity_job_t *job,
		     KDRV_VDOENC_PARAM *p)
{
	const struct video_buf_t *in = &job->in_buf.buf[0], *out = &job->out_buf.buf[0];

	memset(p, 0, sizeof(*p));
	p->y_addr = in->addr_pa;
	p->c_addr = in->addr_pa + cfg->c_ofs;
	p->y_line_offset = cfg->y_lofs;
	p->c_line_offset = cfg->c_lofs;
	p->src_ddr_id = in->ddr_id;
	p->bs_addr_pa = out->addr_pa;
	p->bs_size = out->size;
	p->bs_ddr_id = out->ddr_id;
	p->src_cmps_en = cfg->in.src_fmt == VENC_FMT_YUV420_SCE;
}

static unsigned int put(struct video_property_t *p, unsigned int n, unsigned int max,
			unsigned int id, unsigned int value)
{
	if (n < max) {
		p[n].id = id;
		p[n].pch = 0;
		p[n].value = value;
		return n + 1;
	}
	return n;
}

/* em's slice type: 2 I, 4 key P, 0 P (the vendor's mapping) */
static unsigned int em_slice_type(unsigned int t)
{
	return t == KDRV_VODENC_I_SLICE ? 2 : t == KDRV_VODENC_KP_SLICE ? 4 : 0;
}

unsigned int venc_h26x_result_props(const KDRV_VDOENC_RESULT *r, struct video_property_t *p,
				    unsigned int max)
{
	unsigned int n = 0;
	int ok = r->status == KDRV_VDOENC_OK;

	if (!max)
		return 0;
	max--;			/* room for the end mark */
	n = put(p, n, max, 0x809, em_slice_type(r->slice_type));
	n = put(p, n, max, VENC_PROP_STREAM_SZ, ok ? r->bs_len : 0);
	n = put(p, n, max, 0x814, (unsigned int)r->vps_offset);
	n = put(p, n, max, 0x812, (unsigned int)r->sps_offset);
	n = put(p, n, max, 0x813, (unsigned int)r->pps_offset);
	n = put(p, n, max, 0x815, (unsigned int)r->bs_offset);
	n = put(p, n, max, 0x816, r->svc_layer);
	n = put(p, n, max, 0x833, r->inter_mb_cnt);
	n = put(p, n, max, 0x830, r->intra16_mb_cnt);
	n = put(p, n, max, 0x831, r->intra8_mb_cnt);
	n = put(p, n, max, 0x832, r->intra4_mb_cnt);
	n = put(p, n, max, 0x834, r->skip_mb_cnt);
	n = put(p, n, max, 0x840, r->intra32_cu_num);
	n = put(p, n, max, 0x841, r->intra16_cu_num);
	n = put(p, n, max, 0x842, r->intra8_cu_num);
	n = put(p, n, max, 0x843, r->inter64_cu_num);
	n = put(p, n, max, 0x844, r->inter32_cu_num);
	n = put(p, n, max, 0x845, r->inter16_cu_num);
	n = put(p, n, max, 0x846, r->skip_cu_num);
	n = put(p, n, max, 0x847, r->merge_cu_num);
	n = put(p, n, max, 0x850, r->y_psne_mse);
	n = put(p, n, max, 0x851, r->u_psne_mse);
	n = put(p, n, max, 0x852, r->v_psne_mse);
	n = put(p, n, max, 0x853, r->frame_qp);
	n = put(p, n, max, 0x854, r->evbr_still_state);
	n = put(p, n, max, 0x855, r->motion_ratio);
	p[n].id = 0;
	p[n].pch = 0;
	p[n].value = 0;
	return n;
}

/* ---- JPEG ---- */

void venc_jpeg_parse_props(struct venc_jpeg_in *in, const struct video_property_t *p,
			   unsigned int max)
{
	unsigned int i;

	for (i = 0; p && i < max && p[i].id; i++) {
		unsigned int v = p[i].value;

		switch (p[i].id) {
		case VENC_PROP_SRC_FMT:
			in->src_fmt = v;
			break;
		case VENC_PROP_SRC_DIM:
			in->src_dim = v;
			break;
		case VENC_PROP_SRC_BG_DIM:
			in->src_bg_dim = v;
			break;
		case VENC_PROP_RESTART:
			in->restart = v;
			break;
		case VENC_PROP_IMG_QUALITY:
			in->quality = v;
			break;
		case VENC_PROP_QUALITY:
			in->qp_value = v;
			break;
		case VENC_PROP_FLIP_ROT:
			in->rotate = v;
			break;
		case VENC_PROP_BITRATE:
			in->rc.bitrate = v;
			break;
		case VENC_PROP_VBR_MODE:
			in->rc.vbr_mode = v;
			break;
		case VENC_PROP_MIN_QUALITY:
			in->rc.min_quality = v;
			break;
		case VENC_PROP_MAX_QUALITY:
			in->rc.max_quality = v;
			break;
		case VENC_PROP_FR_BASE:
			in->rc.frame_rate_base = v;
			break;
		case VENC_PROP_FR_INCR:
			in->rc.frame_rate_incr = v;
			break;
		}
	}
	in->rc.base_qp = in->qp_value ? in->qp_value : in->quality;
	/* jpeg_vbr_mode 2 is fixed quality: no rate control (as the vendor) */
	in->rc.enable = in->rc.bitrate && in->rc.vbr_mode != 2;
}

int venc_jpeg_param(const struct venc_jpeg_in *in, const struct video_entity_job_t *job,
		    KDRV_VDOJPGE_PARAM *p, const char **why)
{
	const struct video_buf_t *src = &job->in_buf.buf[0], *out = &job->out_buf.buf[0];
	unsigned int w = in->src_dim >> 16, h = in->src_dim & 0xffff;
	unsigned int bw = in->src_bg_dim >> 16, bh = in->src_bg_dim & 0xffff;
	unsigned int q = in->quality ? in->quality : in->qp_value;

	if (bw < w || bh < h) {		/* no (or a smaller) buffer size: the picture's */
		bw = w;
		bh = h;
	}
#ifdef VENC_JPEG_MB
	/*
	 * NA51068's kflow_videoenc.ko takes only YUV420 MB (16x16 tiles) for
	 * JPEG: its engine always reads the source in MB scan.
	 */
	if (in->src_fmt != VENC_FMT_YUV420_MB) {
		*why = "JPEGENC only supports KDRV_JPEGYUV_FORMAT_420 (YUV420 MB)";
		return -1;
	}
#else
	if (in->src_fmt != VENC_FMT_YUV420 && in->src_fmt != VENC_FMT_YUV420_SCE) {
		*why = "JPEGENC only supports YUV420";
		return -1;
	}
#endif
	if (!w || !h) {
		*why = "source size";
		return -1;
	}
	memset(p, 0, sizeof(*p));
	p->job_id = job->id;
	p->y_addr = src->addr_pa;
	p->c_addr = src->addr_pa + bw * bh;
	p->y_line_offset = bw;
	p->c_line_offset = bw;
	p->src_ddr_id = src->ddr_id;
	p->bs_addr_pa = out->addr_pa;
	p->bs_addr_va = out->addr_va;
	p->bs_size = out->size;
	p->bs_ddr_id = out->ddr_id;
	p->src_cmps_en = in->src_fmt == VENC_FMT_YUV420_SCE;
	p->quality = q ? (q > 100 ? 100 : q) : 50;
	p->retstart_interval = in->restart;
	p->encode_width = w;
	p->encode_height = h;
	p->in_fmt = in->src_fmt == VENC_FMT_YUV420_MB ? KDRV_JPEGYUV_FORMAT_420MB :
		    KDRV_JPEGYUV_FORMAT_420;
	p->rotation_type = in->rotate;
	return 0;
}

unsigned int venc_jpeg_result_props(const KDRV_VDOJPGE_RESULT *r, struct video_property_t *p,
				    unsigned int max)
{
	unsigned int n = 0;

	if (!max)
		return 0;
	max--;
	/* the stream size first: downstream relies on it */
	n = put(p, n, max, VENC_PROP_STREAM_SZ, r->status == KDRV_VDOJPGE_OK ? r->bs_len : 0);
	n = put(p, n, max, VENC_PROP_STREAM_OFS, 0);
	/* every picture is intra; usr_proc's synchronous encode wants a type */
	n = put(p, n, max, 0x809, 2);
	p[n].id = 0;
	p[n].pch = 0;
	p[n].value = 0;
	return n;
}

void venc_jpeg_rc(const struct venc_jpeg_in *in, KDRV_VDOJPGE_RC *rc)
{
	memset(rc, 0, sizeof(*rc));
	rc->enable = in->rc.enable;
	rc->base_qp = in->rc.base_qp;
	rc->vbr_mode = in->rc.vbr_mode == 1;
	rc->min_quality = in->rc.min_quality;
	rc->max_quality = in->rc.max_quality;
	rc->bitrate = in->rc.bitrate;
	rc->frame_rate_base = in->rc.frame_rate_base;
	rc->frame_rate_incr = in->rc.frame_rate_incr;
}

unsigned long long venc_osg_graph_bytes(unsigned int type, unsigned int width,
					unsigned int height, unsigned int line_offset)
{
	static const unsigned char bits[7] = { 16, 32, 16, 16, 1, 2, 4 };
	unsigned long long row;

	/* the engine takes 13 bits of each: anything wider would be read narrowed */
	if (!width || !height || width > VENC_OSG_DIM_MAX || height > VENC_OSG_DIM_MAX)
		return 0;
	row = ((unsigned long long)width * (type < 7 ? bits[type] : 32) + 7) / 8;
	if (row < line_offset)
		row = line_offset;
	return row * height;
}

/*
 * OSG window alpha: the user's 0..7 to the engine's 0..255, as the vendor
 * (steps 0, 1, 2, 3, 4, 5, 6, 8 of 8); above 7 is taken as 7. *clamped
 * says whether it was.
 *
 * VENC_OSG_ALPHA_8BIT (NA51068): the user's value is the engine's already.
 * NA51068's kflow_videoenc.ko copies H26X_ENC_IOC_SET_OSG_WIN's bg / fg
 * alpha into the kdrv window unchanged (its HDAL of Nov 2021 sets fg 255),
 * and has no "over max alpha" check or message.
 */
#ifdef VENC_OSG_ALPHA_8BIT
unsigned char venc_osg_alpha(unsigned int a, int *clamped)
{
	*clamped = a > 255;
	return (unsigned char)(a > 255 ? 255 : a);
}
#else
unsigned char venc_osg_alpha(unsigned int a, int *clamped)
{
	static const unsigned char step[8] = { 0, 1, 2, 3, 4, 5, 6, 8 };

	*clamped = a > 7;
	if (a > 7)
		a = 7;
	return (unsigned char)(255 * step[a] / 8);
}
#endif
