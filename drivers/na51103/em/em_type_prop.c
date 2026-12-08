// SPDX-License-Identifier: GPL-2.0
/*
 * open_em: per-entity-type property handling without kernel services (see
 * em_type.h). Built into the module and, through tests/em_test.c, on the
 * host. Behaviour as described in docs/em-ms.md ("Entity types").
 */
#ifndef HOST_TEST
#include <linux/kernel.h>
#include <linux/string.h>
#else
#include <stddef.h>
#include <string.h>
#endif
#include "em_prop.h"
#include "em_type.h"

#define NV	EM_PROPERTY_NULL_VALUE
#define N_OF(a)	((int)(sizeof(a) / sizeof((a)[0])))

/* ---- the steps of each type ---- */

static const struct {
	int type;
	unsigned int steps;
} type_steps[] = {
	{ TYPE_CAPTURE, EM_T_BUILD | EM_T_PREPARE | EM_T_MERGE | EM_T_SPEC },
	{ TYPE_DECODER, EM_T_BUILD | EM_T_PRE | EM_T_POST | EM_T_PREPARE | EM_T_MERGE | EM_T_SPEC },
	{ TYPE_ENCODER, 0 },
	{ TYPE_H26X_ENC, EM_T_BUILD | EM_T_PRE | EM_T_POST | EM_T_SIGNAL | EM_T_PREPARE |
			 EM_T_MERGE | EM_T_SPEC },
	{ TYPE_JPEG_ENC, EM_T_BUILD | EM_T_PRE | EM_T_POST | EM_T_PREPARE | EM_T_MERGE | EM_T_SPEC },
	{ TYPE_VPE, EM_T_BUILD | EM_T_PRE | EM_T_PREPARE | EM_T_MERGE | EM_T_SPEC },
	{ TYPE_DI, EM_T_BUILD | EM_T_PRE | EM_T_PREPARE | EM_T_MERGE | EM_T_SPEC },
	{ TYPE_OSG, EM_T_BUILD | EM_T_DATA | EM_T_PREPARE | EM_T_MERGE | EM_T_SPEC },
	{ TYPE_DISPLAY0, EM_T_BUILD | EM_T_PREPARE | EM_T_SPEC },
	{ TYPE_DISPLAY1, EM_T_BUILD | EM_T_PREPARE | EM_T_SPEC },
	{ TYPE_DISPLAY2, EM_T_BUILD | EM_T_PREPARE | EM_T_SPEC },
	{ TYPE_DISPLAY3, EM_T_BUILD | EM_T_PREPARE | EM_T_SPEC },
	{ TYPE_AU_RENDER, EM_T_BUILD | EM_T_PRE | EM_T_POST | EM_T_PREPARE },
	{ TYPE_AU_GRAB, EM_T_BUILD | EM_T_PRE | EM_T_POST | EM_T_PREPARE | EM_T_MERGE | EM_T_SPEC },
	{ TYPE_DATAIN, EM_T_BUILD | EM_T_PRE | EM_T_POST | EM_T_PREPARE | EM_T_MERGE },
	{ TYPE_DATAOUT, EM_T_BUILD | EM_T_PREPARE },
	{ TYPE_IVS, EM_T_BUILD | EM_T_DATA | EM_T_PRE | EM_T_POST | EM_T_PREPARE | EM_T_MERGE },
	{ TYPE_3DNR, EM_T_BUILD | EM_T_PREPARE | EM_T_MERGE },
};

unsigned int em_type_steps(int type)
{
	int i;

	for (i = 0; i < N_OF(type_steps); i++)
		if (type_steps[i].type == type)
			return type_steps[i].steps;
	return 0;
}

/* ---- list writer: an overflow sticks, the caller checks once ---- */

struct plist {
	struct video_properties_t *l;
	int n;
	int err;
};

static void pl_init(struct plist *w, struct video_properties_t *l, int start)
{
	w->l = l;
	w->n = start;
	w->err = !l || !l->p || start < 0;
}

/* writes an entry, also a "not set" value (as the vendor's copies do) */
static void pl_put(struct plist *w, int pch, int id, unsigned int v)
{
	if (w->err || w->n >= (int)w->l->max_p_num) {
		w->err = 1;
		return;
	}
	w->l->p[w->n].pch = (unsigned int)pch & 0xff;
	w->l->p[w->n].id = (unsigned int)id & 0xffffff;
	w->l->p[w->n].value = v;
	w->n++;
}

/* a builder's entry: a "not set" value is left out */
static void pl_add(struct plist *w, int pch, int id, unsigned int v)
{
	if (v != NV)
		pl_put(w, pch, id, v);
}

static void pl_copy(struct plist *w, const struct video_property_t *p)
{
	pl_put(w, p->pch, p->id, p->value);
}

/*
 * Ends the list; the count, or -1 if an entry did not fit. A full list
 * needs no end mark: a list ends at max_p_num or at the first id 0. (A
 * bound AArch64 dataout job takes 32 entries: the encoder's 31 buffer
 * properties, which hold the parameter address in two ids there, and the
 * version's frame rate; the vendor's em writes the 32 and then its end
 * mark past the list.)
 */
static int pl_end(struct plist *w)
{
	if (w->err)
		return -1;
	em_props_end(w->l, w->n);
	return w->n;
}

static int in_ids(unsigned int id, const unsigned short *ids, int n)
{
	int i;

	for (i = 0; i < n; i++)
		if (ids[i] == id)
			return 1;
	return 0;
}

/* ---- em_set_param(): data -> properties ---- */

static void build_decode(struct plist *w, const struct video_data_decode_t *d)
{
	int c = (int)d->pch;

	pl_add(w, c, ID_DST_XY, d->dst_xy);
	pl_add(w, c, ID_DST_BG_DIM, d->dst_bg_dim);
	pl_add(w, c, ID_BITSTREAM_SIZE, d->bitstream_size);
	pl_add(w, c, ID_DST_FMT, d->dst_fmt);
	pl_add(w, c, ID_YUV_WIDTH_THRESHOLD, d->yuv_width_threshold);
	pl_add(w, c, ID_SUB_YUV, d->sub_yuv_ratio);
	pl_add(w, c, ID_MAX_REF_NUM, d->max_ref_num);
	pl_add(w, c, ID_SUB_BG_DIM, d->sub_bg_dim);
	pl_add(w, c, ID_DEC_OUT_MODE, d->dec_out_mode);
	pl_add(w, c, ID_SRC_FMT, d->src_fmt);
	pl_add(w, c, ID_SUB_YUV_FRAC, d->sub_yuv_frac);
}

static void build_h26x(struct plist *w, struct video_data_h26x_enc_t *d, int ver)
{
	int c = (int)d->pch;

	pl_add(w, c, ID_SRC_FMT, d->src_fmt);
	pl_add(w, c, ID_SRC_BG_DIM, d->src_bg_dim);
	pl_add(w, c, ID_SRC_XY, d->src_xy);
	pl_add(w, c, ID_SRC_DIM, d->src_dim);
	if (d->hdal_params.ver) {
		/* the encoder reads everything else from the parameter set */
		d->hdal_params.param_ver = (unsigned int)ver;
		pl_add(w, c, ID_H26X_PARAM_ADDR, (unsigned int)(uintptr_t)&d->hdal_params);
#if NVT_ABI_64
		/* a kernel address: the high half in the next id (vendor aarch64 em) */
		pl_add(w, c, ID_H26X_PARAM_ADDR2,
		       (unsigned int)((uintptr_t)&d->hdal_params >> 32));
#endif
		return;
	}
	pl_add(w, c, ID_SRC_FRAME_RATE, d->src_frame_rate);
	pl_add(w, c, ID_ENC_FEATURE, d->enc_feature);
	pl_add(w, c, ID_FPS_RATIO, d->fps_ratio);
	pl_add(w, c, ID_DIDN_MODE, d->didn_mode);
	pl_add(w, c, ID_IDR_INTERVAL, d->idr_interval);
	pl_add(w, c, ID_BITRATE, d->bitrate);
	pl_add(w, c, ID_RC_MODE, d->rc_mode);
	pl_add(w, c, ID_RC_FEATURE, d->rc_feature);
	pl_add(w, c, ID_I_QP_VALUE, d->i_qp_value);
	pl_add(w, c, ID_P_QP_VALUE, d->p_qp_value);
	pl_add(w, c, ID_VUI_FORMAT_PARAM, d->vui_format_param);
	pl_add(w, c, ID_VUI_SAR_PARAM, d->vui_sar_param);
	pl_add(w, c, ID_SLICE_TYPE, d->slice_type);
	pl_add(w, c, ID_PROFILE, d->profile);
	pl_add(w, c, ID_FLIP_ROTATE, d->flip_rotate);
	pl_add(w, c, ID_QP_OFFSET, d->qp_offset);
	pl_add(w, c, ID_AQ, d->aq_value);
	pl_add(w, c, ID_EVBR_QP, d->evbr_qp);
}

static void build_jpeg(struct plist *w, const struct video_data_jpeg_e_t *d)
{
	int c = (int)d->pch;

	pl_add(w, c, ID_SRC_FMT, d->src_fmt);
	pl_add(w, c, ID_SRC_BG_DIM, d->src_bg_dim);
	pl_add(w, c, ID_SRC_XY, d->src_xy);
	pl_add(w, c, ID_SRC_DIM, d->src_dim);
	pl_add(w, c, ID_RESTART_INTERVAL, d->restart_interval);
	pl_add(w, c, ID_FLIP_ROTATE, d->flip_rotate);
	pl_add(w, c, ID_JPEG_VBR_MODE, d->vbr_mode);
	pl_add(w, c, ID_BITRATE, d->bitrate);
	pl_add(w, c, ID_QP_VALUE, d->qp_value);
	pl_add(w, c, ID_MIN_QP_VALUE, d->min_qp_value);
	pl_add(w, c, ID_MAX_QP_VALUE, d->max_qp_value);
	pl_add(w, c, ID_FRAME_RATE_BASE, d->frame_rate_base);
	pl_add(w, c, ID_FRAME_RATE_INCR, d->frame_rate_incr);
}

static void build_vpe(struct plist *w, const struct video_data_vpe_t *d)
{
	const struct vpe_pch_param *p = NULL;
	unsigned int i;
	int c;

	if (d->max_pch_index == NV)
		return;
	/* the first channel entry that is set (0..max_pch_index) */
	for (i = 0; i <= d->max_pch_index && i < EM_SMALL_PCH_COUNT; i++)
		if (d->pch_param[i].pch != NV) {
			p = &d->pch_param[i];
			break;
		}
	if (!p)
		return;
	c = (int)p->pch;
	pl_add(w, c, ID_SRC_FMT, p->src_fmt);
	pl_add(w, c, ID_SRC_BG_DIM, p->src_bg_dim);
	pl_add(w, c, ID_SRC_XY, p->src_xy);
	pl_add(w, c, ID_SRC_DIM, p->src_dim);
	pl_add(w, c, ID_DST_FMT, p->dst_fmt);
	pl_add(w, c, ID_DST_BG_DIM, p->dst_bg_dim);
	pl_add(w, c, ID_DST_XY, p->dst_xy);
	pl_add(w, c, ID_DST_DIM, p->dst_dim);
	pl_add(w, c, ID_DUP_DST_BG_DIM, p->dup_dst_bg_dim);
	pl_add(w, c, ID_VPE_FEATURE, p->vpe_feature);
	pl_add(w, c, ID_IMAGE_QUALITY, p->image_quality);
	if (p->flip_rotate)
		pl_add(w, c, ID_FLIP_ROTATE, p->flip_rotate);
	pl_add(w, c, ID_BUF_OFFSET, p->buf_offset);
	pl_add(w, c, ID_BUF_SIZE, p->buf_size);
	pl_add(w, c, ID_DST_XY2, p->dst_xy2);
	pl_add(w, c, ID_DST_DIM2, p->dst_dim2);
	pl_add(w, c, ID_HOLE_XY, p->hole_xy);
	pl_add(w, c, ID_HOLE_DIM, p->hole_dim);
	pl_add(w, c, ID_CAS_SCL_RATIO, p->cas_scl_ratio);
	pl_add(w, c, ID_CAS_SCL_OFFSET, p->cas_scl_offset);
	pl_add(w, c, ID_SUB_RATIO_THLD, p->sub_ratio_thld);
}

static void build_di(struct plist *w, const struct video_data_di_t *d)
{
	const struct di_pch_param *p = &d->pch_param;
	int c = (int)p->pch;

	if (d->max_pch_index == NV)
		return;
	pl_add(w, c, ID_SRC_FMT, p->src_fmt);
	pl_add(w, c, ID_SRC_BG_DIM, p->src_bg_dim);
	pl_add(w, c, ID_SRC_DIM, p->src_dim);
	pl_add(w, c, ID_DST_FMT, p->dst_fmt);
	pl_add(w, c, ID_DST_BG_DIM, p->dst_bg_dim);
	pl_add(w, c, ID_DST_DIM, p->dst_dim);
	if (p->didn_mode)
		pl_add(w, c, ID_DIDN_MODE, p->didn_mode);
}

static void build_osg(struct plist *w, const struct video_data_osg_t *d)
{
	pl_add(w, 0, ID_SRC_BG_DIM, d->src_bg_dim);
	pl_add(w, 0, ID_SRC_FMT, d->src_fmt);
	pl_add(w, 0, ID_OSG_PARAM_1, d->osg_param_1);
}

static void build_display(struct plist *w, const struct video_data_display0_t *d)
{
	pl_add(w, 0, ID_SRC_FMT, d->src_fmt);
	pl_add(w, 0, ID_SRC_BG_DIM, d->src_bg_dim);
	pl_add(w, 0, ID_SRC_DIM, d->src_dim);
	pl_add(w, 0, ID_SRC_XY, d->src_xy);
	pl_add(w, 0, ID_SRC_FRAME_RATE, d->src_frame_rate);
	pl_add(w, 0, ID_DISP1_DIM, d->disp1_dim);
	pl_add(w, 0, ID_DISP1_XY, d->disp1_xy);
	pl_add(w, 0, ID_DISP_FEATURE, d->feature);
}

static void build_adec(struct plist *w, const struct video_data_adec_t *d)
{
	pl_add(w, 0, ID_AU_SAMPLE_RATE, d->sample_rate);
	pl_add(w, 0, ID_AU_SAMPLE_BITS, d->sample_bits);
	pl_add(w, 0, ID_AU_TRACKS, d->tracks);
	pl_add(w, 0, ID_AU_DEC_TYPE, d->encode_type);
	pl_add(w, 0, ID_AU_CHANNEL_BMP, d->ch_bmp);
	pl_add(w, 0, ID_AU_CHANNEL_BMP2, d->ch_bmp2);
	pl_add(w, 0, ID_BITSTREAM_SIZE, d->bitstream_size);
	pl_add(w, 0, ID_AU_BLOCK_SIZE, d->block_size);
	pl_add(w, 0, ID_AU_RESAMPLE_RATIO, d->resample_ratio);
}

/* -1: the channels' buffer lengths differ */
static int build_aenc(struct plist *w, const struct video_data_aenc_t *d)
{
	unsigned int i, len = 0;

	for (i = 0; d->max_pch_index != NV && i <= d->max_pch_index && i < EM_LARGE_PCH_COUNT;
	     i++) {
		const struct aenc_pch_param *p = &d->pch_param[i];

		if (p->pch == NV)
			break;
		if (!len)
			len = p->buf_length;
		else if (len != p->buf_length)
			return -1;
		pl_add(w, (int)p->pch, ID_AU_TYPE_BUFLEN, p->enctype_buflen);
	}
	pl_add(w, 0, ID_AU_SAMPLE_RATE, d->sample_rate);
	pl_add(w, 0, ID_AU_SAMPLE_BITS, d->sample_bits);
	pl_add(w, 0, ID_AU_TRACKS, d->tracks);
	pl_add(w, 0, ID_AU_CHANNEL_BMP, d->ch_bmp);
	pl_add(w, 0, ID_AU_CHANNEL_BMP2, d->ch_bmp2);
	pl_add(w, 0, ID_AU_FRAME_SAMPLES, d->frame_samples);
	return 0;
}

static void build_datain(struct plist *w, const struct video_data_datain_t *d)
{
	int c = (int)d->pch;

	pl_add(w, c, ID_SLICE_TYPE, d->slice_type);
	pl_add(w, c, ID_SRC_XY, 0);
	pl_add(w, c, ID_SRC_DIM, d->dim);
	pl_add(w, c, ID_SRC_BG_DIM, d->bg_dim);
	if (d->side_info_size) {
		pl_add(w, c, ID_SIDE_INFO_OFFSET, d->side_info_offset);
		pl_add(w, c, ID_SIDE_INFO_SIZE, d->side_info_size);
	}
}

static void build_dataout(struct plist *w, const struct video_data_dataout_t *d)
{
	pl_add(w, 0, ID_IDENTIFIER, d->identifier);
	pl_add(w, 0, ID_BITSTREAM_SIZE, d->bs_size);
	pl_add(w, 0, ID_SRC_FRAME_RATE, d->frame_rate);
	pl_add(w, 0, ID_SLICE_TYPE, d->slice_type);
	pl_add(w, 0, ID_MD_OFFSET, d->md_offset);
}

static void build_ivs(struct plist *w, const struct video_data_ivs_t *d)
{
	pl_add(w, 0, ID_IVS_TYPE, d->ivs_type);
	pl_add(w, 0, ID_SRC_FMT, d->src_fmt);
	pl_add(w, 0, ID_SRC_BG_DIM, d->src_bg_dim);
}

int em_build_property(int type, void *drv, int ver, int pch, struct video_properties_t *props)
{
	struct plist w;

	if (type == TYPE_CAPTURE)
		return em_cap_build_property(drv, pch, props);
	pl_init(&w, props, 0);
	switch (type) {
	case TYPE_DECODER:
		build_decode(&w, drv);
		break;
	case TYPE_H26X_ENC:
		build_h26x(&w, drv, ver);
		break;
	case TYPE_JPEG_ENC:
		build_jpeg(&w, drv);
		break;
	case TYPE_VPE:
		build_vpe(&w, drv);
		break;
	case TYPE_DI:
		build_di(&w, drv);
		break;
	case TYPE_OSG:
		build_osg(&w, drv);
		break;
	case TYPE_DISPLAY0:
	case TYPE_DISPLAY1:
	case TYPE_DISPLAY2:
	case TYPE_DISPLAY3:
		build_display(&w, drv);
		break;
	case TYPE_AU_RENDER:
		build_adec(&w, drv);
		break;
	case TYPE_AU_GRAB:
		if (build_aenc(&w, drv) < 0)
			return -1;
		break;
	case TYPE_DATAIN:
		build_datain(&w, drv);
		break;
	case TYPE_DATAOUT:
		build_dataout(&w, drv);
		break;
	case TYPE_IVS:
		build_ivs(&w, drv);
		break;
	case TYPE_3DNR:
		break;		/* no properties */
	default:
		return -2;
	}
	return pl_end(&w);
}

void em_build_data(int type, void *drv, const struct video_properties_t *props)
{
	int i, n = em_props_count(props);

	for (i = 0; i < n; i++) {
		unsigned int id = props->p[i].id, v = props->p[i].value;

		if (type == TYPE_OSG) {
			struct video_data_osg_t *d = drv;

			if (id == ID_SRC_BG_DIM)
				d->src_bg_dim = v;
			else if (id == ID_SRC_FMT)
				d->src_fmt = v;
			else if (id == ID_OSG_PARAM_1)
				d->osg_param_1 = v;
		} else if (type == TYPE_IVS) {
			struct video_data_ivs_t *d = drv;

			if (id == ID_SRC_BG_DIM)
				d->src_bg_dim = v;
			else if (id == ID_IVS_TYPE)
				d->ivs_type = v;
			else if (id == ID_SRC_FMT)
				d->src_fmt = v;
		}
	}
}

/* ---- prepare_job_in ---- */

static int count(const struct video_properties_t *l)
{
	return l && l->p ? em_props_count(l) : 0;
}

/* the version's properties as they are (capture, osg, display, audio grab, datain, ivs) */
static void prep_copy(struct plist *w, const struct em_prepare *c)
{
	int i, n = count(c->ver);

	for (i = 0; i < n; i++)
		pl_copy(w, &c->ver->p[i]);
}

/*
 * The version's properties; before those of each channel, what the upstream
 * entity passed for that channel and pick() accepts (pick returns the id
 * to write, 0 to skip, -1 for one the type does not expect).
 */
static void prep_per_channel(struct plist *w, struct em_prepare *c, int (*pick)(unsigned int id))
{
	int i, j, nv = count(c->ver), nu = count(c->up), last = -1;

	for (i = 0; i < nv; i++) {
		const struct video_property_t *p = &c->ver->p[i];

		if ((int)p->pch != last) {
			for (j = 0; j < nu; j++) {
				const struct video_property_t *u = &c->up->p[j];
				int id;

				if (u->pch != p->pch)
					continue;
				id = pick(u->id);
				if (id < 0) {
					if (!(c->warn & EM_W_UNEXPECTED))
						c->first_bad_id = u->id;
					c->warn |= EM_W_UNEXPECTED;
				} else if (id) {
					pl_put(w, u->pch, id, u->value);
				}
			}
			last = (int)p->pch;
		}
		pl_copy(w, p);
	}
}

/* jpeg: the upstream picture size becomes src_dim, flip_status passes */
static int jpeg_pick(unsigned int id)
{
	if (id == ID_DST_DIM)
		return ID_SRC_DIM;
	return id == ID_FLIP_STATUS ? (int)id : 0;
}

/* decode: timestamps, flow control, user flag and bitstream size pass; xy/dims are dropped */
static int decode_pick(unsigned int id)
{
	if ((id >= ID_TIMESTAMP_H && id <= ID_TS_USER_FLAG) || id == ID_BITSTREAM_SIZE)
		return (int)id;
	if (id >= ID_SRC_XY && id <= ID_SRC_BG_DIM)
		return 0;
	return -1;
}

static void prep_h26x(struct plist *w, const struct em_prepare *c)
{
	static const unsigned short pass[] = { ID_FLIP_STATUS, ID_SRC_TYPE, ID_FRAME_INTERLACE,
					       ID_TIMESTAMP_H, ID_TIMESTAMP_L };
	int i, n = count(c->up);

	for (i = 0; i < n; i++)
		if (in_ids(c->up->p[i].id, pass, N_OF(pass)))
			pl_copy(w, &c->up->p[i]);
	prep_copy(w, c);
}

static void prep_adec(struct plist *w, const struct em_prepare *c)
{
	int i, n = count(c->up);

	prep_copy(w, c);
	for (i = 0; i < n; i++)
		pl_copy(w, &c->up->p[i]);
}

/* ivs: the version's properties; upstream properties other than frame_interlace are reported */
static void prep_ivs(struct plist *w, struct em_prepare *c)
{
	int i, j, nv = count(c->ver), nu = count(c->up), last = -1;

	for (i = 0; i < nv; i++) {
		if ((int)c->ver->p[i].pch != last) {
			last = (int)c->ver->p[i].pch;
			for (j = 0; j < nu; j++)
				if ((int)c->up->p[j].pch == last &&
				    c->up->p[j].id != ID_FRAME_INTERLACE) {
					if (!(c->warn & EM_W_UNEXPECTED))
						c->first_bad_id = c->up->p[j].id;
					c->warn |= EM_W_UNEXPECTED;
				}
		}
		pl_copy(w, &c->ver->p[i]);
	}
}

/*
 * di: upstream cap_feature, frame_interlace, flip_status, buf_clean and
 * yuv_range pass; its dst_dim becomes the job's dst_dim followed by the
 * version's formats and sizes (the version's list itself is then not
 * used); without one, the version's list is used if it has both
 * background sizes. Any other upstream property fails the job.
 */
static int prep_di(struct plist *w, struct em_prepare *c)
{
	static const unsigned short pass[] = { ID_CAP_FEATURE, ID_FRAME_INTERLACE, ID_FLIP_STATUS,
					       ID_BUF_CLEAN, ID_YUV_RANGE };
	static const unsigned short skip[] = { ID_DST_BG_DIM, ID_SRC_TYPE, ID_SRC_XY, ID_SRC_DIM,
					       ID_SRC_BG_DIM };
	unsigned int src_fmt = em_props_value(c->ver, ID_SRC_FMT, 0);
	unsigned int src_bg = em_props_value(c->ver, ID_SRC_BG_DIM, 0);
	unsigned int src_dim = em_props_value(c->ver, ID_SRC_DIM, 0);
	unsigned int dst_fmt = em_props_value(c->ver, ID_DST_FMT, 0);
	unsigned int dst_bg = em_props_value(c->ver, ID_DST_BG_DIM, 0);
	unsigned int didn = em_props_value(c->ver, ID_DIDN_MODE, 0);
	int i, n = count(c->up), expanded = 0;

	/* the vendor read missing ones as 0 */
	if (src_fmt == NV)
		src_fmt = 0;
	if (src_bg == NV)
		src_bg = 0;
	if (src_dim == NV)
		src_dim = 0;
	if (dst_fmt == NV)
		dst_fmt = 0;
	if (dst_bg == NV)
		dst_bg = 0;
	if (didn == NV)
		didn = 0;
	for (i = 0; i < n; i++) {
		const struct video_property_t *u = &c->up->p[i];

		if (in_ids(u->id, pass, N_OF(pass))) {
			pl_copy(w, u);
		} else if (u->id == ID_DST_DIM) {
			pl_put(w, u->pch, ID_DST_DIM, u->value);
			pl_put(w, u->pch, ID_SRC_FMT, src_fmt);
			pl_put(w, u->pch, ID_SRC_BG_DIM, src_bg);
			pl_put(w, u->pch, ID_SRC_DIM, src_dim);
			pl_put(w, u->pch, ID_DST_FMT, dst_fmt);
			pl_put(w, u->pch, ID_DST_BG_DIM, dst_bg);
			pl_put(w, u->pch, ID_DIDN_MODE, didn);
			expanded = 1;
		} else if (!in_ids(u->id, skip, N_OF(skip))) {
			c->first_bad_id = u->id;
			c->warn |= EM_W_UNEXPECTED;
			return -1;
		}
	}
	if (!expanded && src_bg && dst_bg)
		prep_copy(w, c);
	return 0;
}

/*
 * dataout: the version's properties (channel 0), then the upstream ones
 * except flip_status, buf_clean, dst_dim and frame_interlace; upstream
 * src_type becomes bitstream_size = the input buffer size (unless the
 * version says raw data). A property both set is reported (the vendor
 * crashed) and passed twice.
 */
static void prep_dataout(struct plist *w, struct em_prepare *c)
{
	static const unsigned short drop[] = { ID_FLIP_STATUS, ID_BUF_CLEAN, ID_DST_DIM,
					       ID_FRAME_INTERLACE };
	int i, nv = count(c->ver), nu = count(c->up);
	int has_bs = 0, has_rate = 0, has_slice = 0, has_md = 0, raw = 0;

	for (i = 0; i < nv; i++) {
		const struct video_property_t *p = &c->ver->p[i];

		if (p->id == ID_BITSTREAM_SIZE)
			has_bs = 1;
		else if (p->id == ID_SRC_FRAME_RATE)
			has_rate = 1;
		else if (p->id == ID_SLICE_TYPE) {
			has_slice = 1;
			if (p->value == EM_SLICE_TYPE_RAW) {
				raw = 1;
				has_bs = 0;
			}
		} else if (p->id == ID_MD_OFFSET)
			has_md = 1;
		pl_put(w, 0, p->id, p->value);
	}
	for (i = 0; i < nu; i++) {
		const struct video_property_t *u = &c->up->p[i];

		if (in_ids(u->id, drop, N_OF(drop)))
			continue;
		if (u->id == ID_SRC_TYPE) {
			if (!raw)
				pl_put(w, u->pch, ID_BITSTREAM_SIZE, c->in_buf_size);
			continue;
		}
		if ((u->id == ID_MD_OFFSET && has_md) || (u->id == ID_BITSTREAM_SIZE && has_bs) ||
		    (u->id == ID_SLICE_TYPE && has_slice) ||
		    (u->id == ID_SRC_FRAME_RATE && has_rate)) {
			if (!(c->warn & EM_W_COLLISION))
				c->first_bad_id = u->id;
			c->warn |= EM_W_COLLISION;
		}
		pl_copy(w, u);
	}
}

/* ---- vpe ---- */

#define VPE_MIN_W	64
#define VPE_MIN_H	64
#define VPE_MAX_W	0x2000
#define VPE_MAX_H	0x2000

int em_vpe_ratio(unsigned int xy, unsigned int dim, unsigned int bg, unsigned int target,
		 unsigned int *out_xy, unsigned int *out_dim)
{
	unsigned int bw = bg >> 16, bh = bg & 0xffff, tw, th;

	if (!bw || !bh)
		return -1;
	if ((target >> 16) && (target & 0xffff)) {
		tw = target >> 16;
		th = target & 0xffff;
	} else {
		tw = bw;
		th = bh;
	}
	*out_xy = ((xy >> 16) * tw / bw) << 16 | (((xy & 0xffff) * th / bh) & 0xffff);
	*out_dim = ((dim >> 16) * tw / bw) << 16 | (((dim & 0xffff) * th / bh) & 0xffff);
	return 0;
}

static int pow2_align(unsigned int a)
{
	return a == 2 || a == 4 || a == 8 || a == 16 || a == 32 || a == 64;
}

unsigned int em_vpe_align(unsigned int v, unsigned int aw, unsigned int ah, int is_dim)
{
	unsigned int w = v >> 16, h = v & 0xffff;

	if (pow2_align(aw))
		w &= ~(aw - 1);
	if (pow2_align(ah))
		h &= ~(ah - 1);
	if (is_dim) {
		if (w < VPE_MIN_W)
			w = VPE_MIN_W;
		if (h < VPE_MIN_H)
			h = VPE_MIN_H;
	}
	if (w > VPE_MAX_W)
		w = VPE_MAX_W;
	if (h > VPE_MAX_H)
		h = VPE_MAX_H;
	return w << 16 | h;
}

int em_vpe_use_sub_yuv(unsigned int target_dim, unsigned int up_bg_dim, unsigned int num,
		       unsigned int den)
{
	return den && (target_dim >> 16) <= num * ((up_bg_dim >> 16) + 3) / den;
}

/* source alignment per buffer type: background, xy, wh (w, h each) */
struct vpe_align {
	unsigned int type, bg_w, bg_h, x, y, w, h;
};

static const struct vpe_align vpe_align_normal[] = {
	{ 0x20, 8, 2, 2, 2, 8, 2 }, { 0x10, 16, 2, 2, 2, 8, 2 }, { 0x11, 32, 2, 2, 2, 8, 2 },
	{ 0x15, 64, 16, 2, 2, 8, 2 }, { 0x16, 64, 16, 2, 2, 8, 2 }, { 0x13, 16, 4, 2, 2, 8, 2 },
	{ 0, 0, 0, 0, 0, 0, 0 },
};

/* rotated (flip_rotate[3:0] 1 or 2) */
static const struct vpe_align vpe_align_rotate[] = {
	{ 0x20, 8, 8, 2, 2, 8, 8 }, { 0x10, 16, 16, 2, 2, 8, 8 }, { 0x11, 32, 32, 2, 2, 8, 8 },
	{ 0x15, 64, 64, 2, 2, 8, 8 }, { 0x16, 64, 64, 2, 2, 8, 8 }, { 0x13, 16, 16, 2, 2, 8, 8 },
	{ 0, 0, 0, 0, 0, 0, 0 },
};

static const struct vpe_align vpe_align_default = { 0, 64, 64, 2, 2, 8, 8 };

static const struct vpe_align *vpe_align_for(unsigned int fmt, unsigned int rotate, int *found)
{
	const struct vpe_align *t = (rotate == 1 || rotate == 2) ? vpe_align_rotate :
								     vpe_align_normal;
	int i;

	*found = 1;
	for (i = 0; i < N_OF(vpe_align_normal); i++)
		if (t[i].type == fmt)
			return &t[i];
	*found = 0;
	return &vpe_align_default;
}

/*
 * vpe: the channel-0 entry of the version's data decides the job's source:
 * the version's properties go in (sub_ratio_thld excepted), plus the
 * upstream ones except the sizes and formats vpe computes itself (src_fmt,
 * src_bg_dim, src_xy, src_dim, src_xy2, src_dim2), from either the
 * version's source window (capture/ISP input) or the decoder's picture,
 * scaled to the real picture size and aligned to the format's alignment.
 */
static void prep_vpe(struct plist *w, struct em_prepare *c)
{
	const struct video_data_vpe_t *d = c->drv;
	const struct vpe_pch_param *p = NULL;
	const struct vpe_align *al;
	unsigned int up_dim = 0, up_bg = 0, cap_feat = 0, sub_yuv = 0, src_type = (unsigned int)-1;
	unsigned int fmt_main = 0, fmt_extra = 0, num = 2, den = 3, use_sub = 0;
	unsigned int fmt, bg, xy, dim, xy2, dim2, align_fmt;
	unsigned int i;
	int nu = count(c->up), nv = count(c->ver), j, found;

	for (i = 0; d && i < d->max_pch_index && i < EM_SMALL_PCH_COUNT; i++)
		if (!d->pch_param[i].pch) {
			p = &d->pch_param[i];
			break;
		}
	if (!p) {
		prep_copy(w, c);
		return;
	}

	for (j = 0; j < nu; j++) {
		const struct video_property_t *u = &c->up->p[j];

		switch (u->id) {
		case ID_DST_DIM:
			up_dim = u->value;
			break;
		case ID_DST_BG_DIM:
			up_bg = u->value;
			break;
		case ID_CAP_FEATURE:
			cap_feat = u->value;
			break;
		case ID_SUB_YUV:
			sub_yuv = u->value;
			break;
		case ID_SRC_TYPE:
			src_type = u->value;
			break;
		case ID_DST_FMT:
			fmt_main = u->value & 0xff;
			fmt_extra = (u->value >> 8) & 0xff;
			break;
		case ID_FLIP_STATUS:
		case ID_BUF_CLEAN:
			if (u->value)
				pl_put(w, 0, u->id, u->value);
			break;
		case ID_YUV_RANGE:
			pl_put(w, 0, u->id, u->value == 2 ? 1 : 0);
			break;
		case ID_SRC_XY:
		case ID_SRC_DIM:
		case ID_SRC_BG_DIM:
		case ID_DST_XY:
			break;
		default:
			pl_copy(w, u);
			break;
		}
	}

	for (j = 0; j < nv; j++) {
		const struct video_property_t *v = &c->ver->p[j];

		if (v->id != ID_SUB_RATIO_THLD) {
			pl_copy(w, v);
			continue;
		}
		if (v->value && p->dst_dim && up_bg) {
			num = v->value >> 16;
			den = v->value & 0xffff;
			if (!num || !den) {
				c->warn |= EM_W_SUB_RATIO;
				num = 2;
				den = 3;
			}
		}
	}

	/* side-by-side capture: the picture is twice as wide */
	if (cap_feat & 0x400)
		up_dim = (up_dim & 0xffff) | (up_dim >> 16) << 17;

	if (src_type) {
		/* capture/ISP: the version's own source window */
		fmt = p->src_fmt;
		align_fmt = fmt;
		bg = p->src_bg_dim;
		if (bg == NV || p->src_xy == NV || p->src_dim == NV) {
			xy = 0;
			dim = up_dim;
		} else if (em_vpe_ratio(p->src_xy, p->src_dim, bg, up_dim, &xy, &dim) < 0) {
			c->warn |= EM_W_CROP;
			return;
		}
	} else {
		/* decoder: its main picture, or its sub picture for small targets */
		use_sub = sub_yuv && em_vpe_use_sub_yuv(p->dst_dim, up_bg, num, den);
		pl_put(w, 0, ID_SUB_RATIO_THLD, den | num << 16);
		pl_put(w, 0, ID_SUB_YUV, use_sub);
		align_fmt = use_sub ? fmt_extra : fmt_main;
		fmt = fmt_main | fmt_extra << 8;
		bg = up_bg;
		if (p->crop_bg_dim == NV || p->crop_xy == NV || p->crop_dim == NV) {
			xy = 0;
			dim = up_dim;
		} else if (em_vpe_ratio(p->crop_xy, p->crop_dim, p->crop_bg_dim, up_dim, &xy,
					&dim) < 0) {
			c->warn |= EM_W_CROP;
			return;
		}
	}

	if ((dim >> 16) < VPE_MIN_W || (dim & 0xffff) < VPE_MIN_H)
		c->warn |= EM_W_SMALL;
	al = vpe_align_for(align_fmt, p->flip_rotate & 0xf, &found);
	if (!found)
		c->warn |= EM_W_FMT;
	bg = em_vpe_align(bg, al->bg_w, al->bg_h, 1);
	xy = em_vpe_align(xy, al->x, al->y, 0);
	dim = em_vpe_align(dim, al->w, al->h, 1);
	if (p->crop_bg_dim2 == NV || p->crop_xy2 == NV || p->crop_dim2 == NV) {
		xy2 = 0;
		dim2 = up_dim;
	} else if (em_vpe_ratio(p->crop_xy2, p->crop_dim2, p->crop_bg_dim2, up_dim, &xy2,
				&dim2) < 0) {
		c->warn |= EM_W_CROP;
		return;
	}
	xy2 = em_vpe_align(xy2, al->x, al->y, 0);
	dim2 = em_vpe_align(dim2, al->w, al->h, 1);
	/* the windows stay inside the background */
	if ((dim >> 16) > (bg >> 16))
		dim = (bg & 0xffff0000) | (dim & 0xffff);
	if ((dim & 0xffff) > (bg & 0xffff))
		dim = (dim & 0xffff0000) | (bg & 0xffff);
	if ((dim2 >> 16) > (bg >> 16))
		dim2 = (bg & 0xffff0000) | (dim2 & 0xffff);
	if ((dim2 & 0xffff) > (bg & 0xffff))
		dim2 = (dim2 & 0xffff0000) | (bg & 0xffff);
	pl_put(w, 0, ID_SRC_FMT, fmt);
	pl_put(w, 0, ID_SRC_BG_DIM, bg);
	pl_put(w, 0, ID_SRC_XY, xy);
	pl_put(w, 0, ID_SRC_DIM, dim);
	pl_put(w, 0, ID_SRC_XY2, xy2);
	pl_put(w, 0, ID_SRC_DIM2, dim2);
}

int em_prepare_job_in(int type, struct em_prepare *c)
{
	struct plist w;

	c->warn = 0;
	c->first_bad_id = 0;
	pl_init(&w, c->in, 0);
	switch (type) {
	case TYPE_CAPTURE:
	case TYPE_OSG:
	case TYPE_DISPLAY0:
	case TYPE_DISPLAY1:
	case TYPE_DISPLAY2:
	case TYPE_DISPLAY3:
	case TYPE_AU_GRAB:
	case TYPE_DATAIN:
		prep_copy(&w, c);
		break;
	case TYPE_DECODER:
		prep_per_channel(&w, c, decode_pick);
		break;
	case TYPE_H26X_ENC:
		prep_h26x(&w, c);
		break;
	case TYPE_JPEG_ENC: {
		int i, n = count(c->up);

		for (i = 0; i < n; i++)
			if (c->up->p[i].id == ID_DST_DIM && (c->up->p[i].value & 0x30001))
				c->warn |= EM_W_ALIGN;
		prep_per_channel(&w, c, jpeg_pick);
		break;
	}
	case TYPE_VPE:
		prep_vpe(&w, c);
		break;
	case TYPE_DI:
		if (prep_di(&w, c) < 0)
			return -1;
		break;
	case TYPE_AU_RENDER:
		prep_adec(&w, c);
		break;
	case TYPE_DATAOUT:
		prep_dataout(&w, c);
		break;
	case TYPE_IVS:
		prep_ivs(&w, c);
		break;
	case TYPE_3DNR:
		break;		/* the vendor's leaves the job without input properties */
	default:
		return -1;
	}
	return pl_end(&w);
}

/* ---- merge_buf_out ---- */

/* entries of src with one of ids; pch < 0: their own channel */
static void take(struct plist *w, const struct video_properties_t *src, const unsigned short *ids,
		 int nids, int pch)
{
	int i, n = count(src);

	for (i = 0; i < n; i++)
		if (!ids || in_ids(src->p[i].id, ids, nids))
			pl_put(w, pch < 0 ? (int)src->p[i].pch : pch, src->p[i].id,
			       src->p[i].value);
}

int em_merge_buf_out(int type, const struct video_properties_t *in,
		     const struct video_properties_t *out, struct video_properties_t *bp,
		     unsigned int *flags)
{
	static const unsigned short dec_in[] = { ID_TIMESTAMP_H, ID_TIMESTAMP_L, ID_TS_USER_FLAG };
	static const unsigned short dec_out[] = { ID_FRAME_INTERLACE, ID_DST_FMT, ID_DST_DIM,
						  ID_DST_BG_DIM, ID_SRC_TYPE, ID_SUB_YUV,
						  ID_YUV_RANGE, ID_SUB_BG_DIM, ID_SIDE_INFO_OFFSET,
						  ID_SIDE_INFO_SIZE, ID_SUB_YUV_FRAC };
	static const unsigned short h26x_in[] = { ID_ENC_FEATURE, ID_SRC_DIM, ID_FPS_RATIO,
						  ID_TIMESTAMP_H, ID_TIMESTAMP_L, ID_IDR_INTERVAL,
						  ID_H26X_PARAM_ADDR, ID_H26X_PARAM_ADDR2,
						  ID_BITRATE };
	static const unsigned short jpeg_out[] = { ID_BITSTREAM_SIZE, ID_BITSTREAM_OFFSET,
						   ID_CHECKSUM };
	static const unsigned short vpe_in[] = { ID_TS_USER_FLAG, ID_IDR_INTERVAL, ID_BITRATE,
						 ID_YUV_RANGE, ID_TIMESTAMP_H, ID_TIMESTAMP_L };
	static const unsigned short di_in[] = { ID_YUV_RANGE, ID_IDR_INTERVAL, ID_BITRATE,
						ID_DST_DIM };
	static const unsigned short osg_in[] = { ID_SRC_FRAME_RATE, ID_SRC_DIM, ID_FRAME_INTERLACE,
						 ID_FLIP_STATUS };
	static const unsigned short aenc_out[] = { ID_AU_BUF_OFFSET, ID_AU_BUF_LENGTH,
						   ID_AU_BS_OFFSET, ID_AU_BS_LENGTH };
	static const unsigned short datain_in[] = { ID_SRC_XY, ID_SRC_DIM, ID_SRC_BG_DIM,
						    ID_SIDE_INFO_OFFSET, ID_SIDE_INFO_SIZE };
	static const unsigned short datain_out[] = { ID_TIMESTAMP_H, ID_TIMESTAMP_L,
						     ID_FLOW_CONTROL, ID_TS_USER_FLAG,
						     ID_BITSTREAM_SIZE, ID_FRAME_INTERLACE };
	static const unsigned short frame_interlace[] = { ID_FRAME_INTERLACE };
	static const unsigned short bs_size[] = { ID_BITSTREAM_SIZE };
	int pch = count(in) ? (int)in->p[0].pch : 0;
	struct plist w;
	int i, n;

	*flags = 0;
	if (type == TYPE_CAPTURE)
		return em_cap_merge_buf_out(in, out, bp);
	switch (type) {
	case TYPE_DECODER:
		pl_init(&w, bp, 0);
		take(&w, in, dec_in, N_OF(dec_in), -1);
		n = count(in);
		for (i = 0; i < n; i++)
			if (in->p[i].id == ID_FLOW_CONTROL && (in->p[i].value & 0xf) == 1)
				*flags |= EM_MERGE_CB_NOT_PUT_NEXT;
		take(&w, out, dec_out, N_OF(dec_out), pch);
		break;
	case TYPE_H26X_ENC:
		pl_init(&w, bp, 0);
		take(&w, in, h26x_in, N_OF(h26x_in), -1);
		take(&w, out, NULL, 0, pch);
		break;
	case TYPE_JPEG_ENC:
		pl_init(&w, bp, count(bp));
		take(&w, out, jpeg_out, N_OF(jpeg_out), pch);
		break;
	case TYPE_VPE:
		pl_init(&w, bp, count(bp));
		n = count(in);
		for (i = 0; i < n; i++)
			if (in_ids(in->p[i].id, vpe_in, N_OF(vpe_in)) &&
			    !em_props_find(bp, (int)in->p[i].id, 0))
				pl_copy(&w, &in->p[i]);
		take(&w, out, frame_interlace, 1, pch);
		break;
	case TYPE_DI:
		pl_init(&w, bp, 0);
		take(&w, in, di_in, N_OF(di_in), -1);
		take(&w, out, frame_interlace, 1, pch);
		break;
	case TYPE_OSG:
		pl_init(&w, bp, 0);
		take(&w, in, osg_in, N_OF(osg_in), pch);
		break;
	case TYPE_AU_GRAB:
		pl_init(&w, bp, count(bp));
		pl_put(&w, pch, ID_SLICE_TYPE, EM_SLICE_TYPE_AUDIO_BS);
		take(&w, out, aenc_out, N_OF(aenc_out), -1);
		break;
	case TYPE_DATAIN:
		pl_init(&w, bp, 0);
		take(&w, in, datain_in, N_OF(datain_in), -1);
		take(&w, out, datain_out, N_OF(datain_out), pch);
		break;
	case TYPE_IVS:
		pl_init(&w, bp, count(bp));
		take(&w, out, bs_size, 1, pch);
		break;
	default:
		return 0;	/* passes nothing */
	}
	return pl_end(&w);
}

/* ---- pre/postprocess parameters ---- */

static void set_prop(struct video_property_t *p, int id, unsigned int v)
{
	p->id = (unsigned int)id;	/* the entity's pch byte is kept */
	p->value = v;
}

void em_h26x_pre_param(struct video_property_t *p, int force_key, unsigned int source_out)
{
	set_prop(&p[0], ID_FORCE_INTRA, force_key ? 1 : 0);
	set_prop(&p[1], ID_SRC_OUT_BUF_PA, source_out);
	p[2].id = 0;
}

void em_adec_pre_param(struct video_property_t *p, unsigned int latency)
{
	set_prop(&p[0], ID_AU_VIDEO_LATENCY, latency);
	p[1].id = 0;
}

void em_used_size(unsigned int bs_len, unsigned int buf0_size, unsigned int used[2])
{
	used[0] = bs_len < buf0_size ? bs_len : buf0_size;
	used[1] = bs_len > buf0_size ? bs_len - buf0_size : 0;
}

/* ---- em_get_entity_buffer_info() ---- */

static unsigned int either(const struct video_properties_t *l, int id1, int id2, int pch)
{
	unsigned int v = em_props_value(l, id1, pch);

	return v != NV ? v : em_props_value(l, id2, pch);
}

int em_buffer_info(int type, int dir, const struct video_properties_t *in,
		   const struct video_properties_t *out, const struct video_properties_t *ver,
		   struct entity_buffer_info_t *info)
{
	unsigned int dim, fmt;
	int i, n, k = 0;

	memset(info, 0, sizeof(*info));
	/* one plane per channel: vpe input and capture output with buf_offset */
	if (((type == TYPE_VPE && dir == 0) || (type == TYPE_CAPTURE && dir == 1)) &&
	    em_props_find(ver, ID_BUF_OFFSET, 0)) {
		n = count(ver);
		for (i = 0; i < n && k < MAX_BUFFER_INDEX; i++) {
			int pch = (int)ver->p[i].pch;

			if (ver->p[i].id != ID_BUF_OFFSET)
				continue;
			if (dir) {
				dim = either(in, ID_DST_DIM, ID_DST_BG_DIM, pch);
				fmt = em_props_value(ver, ID_DST_FMT, pch);
			} else {
				dim = either(in, ID_SRC_DIM, ID_SRC_BG_DIM, pch);
				fmt = em_props_value(ver, ID_SRC_FMT, pch);
			}
			if (fmt == NV || dim == NV)
				return 0;
			info->offset[k] = ver->p[i].value;
			info->width[k] = (unsigned short)(dim >> 16);
			info->height[k] = (unsigned short)dim;
			info->fmt[k] = fmt;
			k++;
		}
		return 1;
	}
	if (!dir) {
		dim = either(in, ID_SRC_BG_DIM, ID_SRC_DIM, 0);
		fmt = em_props_value(ver, ID_SRC_FMT, 0);
	} else if (type == TYPE_DECODER) {
		dim = either(out, ID_DST_BG_DIM, ID_DST_DIM, 0);
		fmt = em_props_value(ver, ID_DST_FMT, 0);
	} else {
		dim = either(in, ID_DST_BG_DIM, ID_DST_DIM, 0);
		fmt = em_props_value(ver, ID_DST_FMT, 0);
	}
	if (fmt == NV || dim == NV)
		return 0;
	info->width[0] = (unsigned short)(dim >> 16);
	info->height[0] = (unsigned short)dim;
	info->fmt[0] = fmt;
	return 1;
}

/* ---- spec and alignment tables ---- */

#define TBIT(t)	(1u << ((t) % 32))

int em_type_spec(int type, void *spec)
{
	if (!(em_type_steps(type) & EM_T_SPEC))
		return -2;
	if (!spec)
		return -1;
	switch (type) {
	case TYPE_CAPTURE: {
		struct em_spec_info_cap *s = spec;

		memset(s, 0, sizeof(*s));
		s->out_type_support[0] = TBIT(0x10) | TBIT(0x11) | TBIT(0x12);
		s->out_type_support[1] = TBIT(0x20) | TBIT(0x21);
		s->max_scale_down_ratio.w = 16;
		s->max_scale_down_ratio.h = 16;
		s->max_quality_scale_down_ratio.w = 8;
		s->max_quality_scale_down_ratio.h = 4;
		s->src_crop_level.x = 2;
		s->src_crop_level.y = 2;
		s->src_crop_level.w = 4;
		s->src_crop_level.h = 2;
		break;
	}
	case TYPE_DECODER: {
		struct em_spec_info_decode *s = spec;
		struct em_spec_info_codec *c[3] = { &s->h264d, &s->h265d, &s->jpegd };
		int i;

		memset(s, 0, sizeof(*s));
		for (i = 0; i < 3; i++) {
			c[i]->is_support = EM_SPEC_SUPPORT;
			c[i]->min_dim.w = 64;
			c[i]->min_dim.h = 64;
			c[i]->max_dim.w = 4096;
			c[i]->max_dim.h = 4096;
		}
		s->h264d.type_support[0] = TBIT(0x10);
		s->h265d.type_support[0] = TBIT(0x13);
		s->jpegd.type_support[0] = TBIT(0x14);
		s->jpegd.type_support[1] = TBIT(0x20);
		break;
	}
	case TYPE_H26X_ENC:
	case TYPE_JPEG_ENC: {
		struct em_spec_info_codec *s = spec;
		int h26x = type == TYPE_H26X_ENC;

		memset(s, 0, sizeof(*s));
		s->is_support = EM_SPEC_SUPPORT;
		s->min_dim.w = h26x ? 320 : 64;
		s->min_dim.h = h26x ? 240 : 64;
		s->max_dim.w = 4096;
		s->max_dim.h = 4096;
		s->align_level.w = h26x ? 8 : 2;
		s->align_level.h = h26x ? 8 : 2;
		s->type_support[0] = h26x ? TBIT(0x10) | TBIT(0x11) : TBIT(0x12);
		break;
	}
	case TYPE_VPE: {
		struct em_spec_info_vpe *s = spec;

		memset(s, 0, sizeof(*s));
		s->min_dim.w = 64;
		s->min_dim.h = 64;
		s->max_dim.w = 0x2000;
		s->max_dim.h = 0x2000;
		s->in_type_support[0] = TBIT(0x10) | TBIT(0x11) | TBIT(0x15);
		s->in_type_support[1] = TBIT(0x20);
		s->out_type_support[0] = TBIT(0x10) | TBIT(0x11);
		s->out_type_support[1] = TBIT(0x20);
		s->pattern_in_type_support[1] = TBIT(0x20);
		break;
	}
	case TYPE_DI: {
		struct em_spec_info_di *s = spec;

		memset(s, 0, sizeof(*s));
		s->in_type_support[1] = TBIT(0x20);
		s->out_type_support[0] = TBIT(0x10) | TBIT(0x12);
		s->out_type_support[1] = TBIT(0x20) | TBIT(0x22);
		break;
	}
	case TYPE_OSG: {
		struct em_spec_info_osg *s = spec;

		memset(s, 0, sizeof(*s));
		s->type_support[0] = TBIT(0x10) | TBIT(0x11) | TBIT(0x12);
		s->type_support[1] = TBIT(0x20) | TBIT(0x21) | TBIT(0x22);
		s->img_type_support[1] = TBIT(0x31) | TBIT(0x32);
		break;
	}
	case TYPE_DISPLAY0:
	case TYPE_DISPLAY1:
	case TYPE_DISPLAY2:
	case TYPE_DISPLAY3: {
		struct em_spec_info_lcd *s = spec;

		memset(s, 0, sizeof(*s));
		s->in_type_support[0] = TBIT(0x10) | TBIT(0x11);
		s->in_type_support[1] = TBIT(0x20) | TBIT(0x21);
		break;
	}
	case TYPE_AU_GRAB: {
		struct em_spec_info_au *s = spec;

		memset(s, 0, sizeof(*s));
		s->codec_type_support[0] = TBIT(1);	/* PCM */
		break;
	}
	default:
		return -2;
	}
	return 0;
}

/* per buffer type: src bg, src xywh, dst bg, dst xywh, rotated src bg */
const struct em_spec_buf_align_level em_align_levels[EM_ALIGN_LEVEL_COUNT] = {
	{ 0x00, { 1, 1 }, { 1, 1, 1, 1 }, { 1, 1 }, { 1, 1, 1, 1 }, { 1, 1 } },
	{ 0x20, { 8, 2 }, { 2, 2, 8, 2 }, { 8, 2 }, { 2, 2, 2, 2 }, { 2, 8 } },
	{ 0x10, { 16, 2 }, { 2, 2, 8, 2 }, { 16, 2 }, { 4, 2, 4, 2 }, { 2, 16 } },
	{ 0x22, { 16, 16 }, { 2, 2, 8, 2 }, { 16, 16 }, { 16, 16, 16, 16 }, { 16, 16 } },
	{ 0x12, { 16, 16 }, { 2, 2, 8, 2 }, { 16, 16 }, { 16, 16, 16, 16 }, { 16, 16 } },
	{ 0x13, { 16, 4 }, { 2, 2, 8, 2 }, { 1, 1 }, { 1, 1, 1, 1 }, { 4, 16 } },
	{ 0x31, { 1, 1 }, { 1, 1, 1, 1 }, { 16, 1 }, { 16, 1, 16, 1 }, { 16, 64 } },
	{ 0x21, { 32, 2 }, { 2, 2, 8, 2 }, { 32, 2 }, { 32, 2, 32, 2 }, { 2, 32 } },
	{ 0x11, { 32, 2 }, { 2, 2, 8, 2 }, { 32, 2 }, { 32, 2, 32, 2 }, { 16, 64 } },
};
