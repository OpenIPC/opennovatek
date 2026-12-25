// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: hd_videoenc (H.264, H.265, JPEG). Paths are input n / output n
 * of devices 0..3, 128 ports each.
 *
 * Bound (an encode line videodec -> videoproc -> videoenc started), the
 * graph's encoder writes into a dataout the application reads with
 * poll_list / recv_list (copies) or pull_out_buf / release_out_buf (by
 * address). Unbound, push_in_buf encodes one picture with a user trigger
 * and pull_out_buf takes the result.
 *
 * Settings are kept per path and used when the line is (re)applied or a
 * picture pushed; the kernel only gets what the application set (the
 * defaults get returns are not sent). Only a key frame request reaches a
 * running encoder at once, as with the vendor library.
 */
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"

static struct hd_enc_cfg *enc_cfg[HD_VIDEOENC_DEVS][HD_VIDEOENC_PORTS];
static pthread_mutex_t enc_mutex = PTHREAD_MUTEX_INITIALIZER;
static int enc_inited;

struct hd_enc_cfg *hd_enc_cfg(unsigned int dev, unsigned int port)
{
	if (dev >= HD_VIDEOENC_DEVS || port >= HD_VIDEOENC_PORTS)
		return NULL;
	return enc_cfg[dev][port];
}

/* a normal path (not a stamp / mask one): its device and port */
static HD_RESULT enc_path(HD_PATH_ID path, unsigned int *dev, unsigned int *port)
{
	enum hd_unit u;
	unsigned int in, out;

	if (hd_unit_dev(HD_UNIT_VIDEOENC, HD_GET_DEV(path), dev) < 0)
		return HD_ERR_DEV;
	if (HD_GET_IN(path) & 0x80)
		return HD_ERR_NOT_SUPPORT;	/* stamps and masks: not done yet */
	if (hd_path_split(path, &u, dev, &in, &out) < 0 || u != HD_UNIT_VIDEOENC || out == ~0u)
		return HD_ERR_PATH;
	*port = out;
	return HD_OK;
}

static struct hd_enc_cfg *cfg_of(HD_PATH_ID path, HD_RESULT *r)
{
	unsigned int dev, port;
	struct hd_enc_cfg *c;

	*r = enc_path(path, &dev, &port);
	if (*r != HD_OK)
		return NULL;
	c = hd_enc_cfg(dev, port);
	if (!c || !c->opened) {
		*r = HD_ERR_NOT_OPEN;
		return NULL;
	}
	return c;
}

/* the defaults get returns before a set (the vendor library's) */
static void enc_defaults(struct hd_enc_cfg *c)
{
	unsigned int k;

	c->in.dim.w = 1920;
	c->in.dim.h = 1080;
	c->in.pxl_fmt = HD_VIDEO_PXLFMT_YUV420;
	c->out.codec_type = HD_CODEC_TYPE_H264;
	c->out.h26x.gop_num = 60;
	c->out.h26x.profile = HD_H264E_HIGH_PROFILE;
	c->out.h26x.level_idc = HD_H264E_LEVEL_4_1;
	c->out.h26x.entropy_mode = HD_H264E_CABAC_CODING;
	c->out.jpeg.image_quality = 40;
	c->vui.matrix_coef = c->vui.transfer_characteristics = c->vui.colour_primaries = 2;
	c->vui.video_format = 5;
	c->rc.rc_mode = HD_RC_MODE_CBR;
	c->rc.cbr.bitrate = 2 * 1024 * 1024;
	c->rc.cbr.frame_rate_base = 30;
	c->rc.cbr.frame_rate_incr = 1;
	c->rc.cbr.init_i_qp = c->rc.cbr.init_p_qp = 26;
	c->rc.cbr.max_i_qp = c->rc.cbr.max_p_qp = 51;
	c->rc.cbr.min_i_qp = c->rc.cbr.min_p_qp = 15;
	c->slice.slice_row_num = 1;
	c->gdr.number = 1;
	for (k = 0; k < HD_VIDEOENC_MAX_DATA_TYPE; k++)
		c->path.data_pool[k].mode = HD_VIDEOENC_POOL_AUTO;
	c->jpeg_rc = (struct hd_jpeg_rc){ 2, 40, 1, 70, 32 * 1024 * 1024, 30, 1 };
}

HD_RESULT hd_videoenc_init(VOID)
{
	HD_RESULT r;

	if (!hd_common_ready())
		return HD_ERR_UNINIT;
	r = hd_bind_init(HD_UNIT_VIDEOENC);
	if (r != HD_OK)
		return r == HD_ERR_INIT ? HD_ERR_NG : r;
	r = hd_chip_venc_init();
	if (r != HD_OK) {
		hd_bind_uninit(HD_UNIT_VIDEOENC);
		return r;
	}
	enc_inited = 1;
	return HD_OK;
}

HD_RESULT hd_videoenc_uninit(VOID)
{
	unsigned int d, p;

	pthread_mutex_lock(&enc_mutex);
	for (d = 0; d < HD_VIDEOENC_DEVS; d++)
		for (p = 0; p < HD_VIDEOENC_PORTS; p++) {
			if (enc_cfg[d][p] && enc_cfg[d][p]->opened)
				hd_chip_venc_close(enc_cfg[d][p]);
			free(enc_cfg[d][p]);
			enc_cfg[d][p] = NULL;
		}
	pthread_mutex_unlock(&enc_mutex);
	if (enc_inited)
		hd_chip_venc_uninit();
	enc_inited = 0;
	return hd_bind_uninit(HD_UNIT_VIDEOENC);
}

HD_RESULT hd_videoenc_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id)
{
	unsigned int dev, port;
	struct hd_enc_cfg *c;
	HD_RESULT r;

	if (!p_path_id)
		return HD_ERR_PARAM;
	if (HD_GET_CTRL(out_id) != HD_CTRL && (HD_GET_IN(in_id) & 0x80))
		return hd_osg_venc_open(in_id, out_id, p_path_id);	/* a stamp or mask of the channel */
	r = hd_bind_open(HD_UNIT_VIDEOENC, in_id, out_id, p_path_id);
	if (r != HD_OK || enc_path(*p_path_id, &dev, &port) != HD_OK)
		return r;
	pthread_mutex_lock(&enc_mutex);
	c = enc_cfg[dev][port];
	if (!c)
		c = enc_cfg[dev][port] = calloc(1, sizeof(*c));
	if (!c) {
		pthread_mutex_unlock(&enc_mutex);
		hd_bind_close(*p_path_id);
		return HD_ERR_NOMEM;
	}
	memset(c, 0, sizeof(*c));
	enc_defaults(c);
	r = hd_chip_venc_open(dev, port, c);
	if (r == HD_OK)
		c->opened = 1;
	pthread_mutex_unlock(&enc_mutex);
	if (r != HD_OK)
		hd_bind_close(*p_path_id);
	return r;
}

HD_RESULT hd_videoenc_close(HD_PATH_ID path_id)
{
	struct hd_enc_cfg *c;
	HD_RESULT r;

	if (HD_GET_CTRL(path_id) == HD_CTRL)
		return hd_bind_close(path_id);
	if (hd_osg_is_path(path_id))
		return hd_osg_venc_close(path_id);
	c = cfg_of(path_id, &r);
	if (!c)
		return r;
	if (c->push_busy || c->pull_busy)
		return HD_ERR_STATE;
	r = hd_bind_close(path_id);
	if (r != HD_OK)
		return r;
	pthread_mutex_lock(&enc_mutex);
	hd_chip_venc_close(c);
	c->opened = 0;
	pthread_mutex_unlock(&enc_mutex);
	return HD_OK;
}

HD_RESULT hd_videoenc_bind(HD_OUT_ID out_id, HD_IN_ID dest_in_id)
{
	(void)out_id;
	(void)dest_in_id;
	return HD_ERR_NOT_SUPPORT;	/* an encoder ends a line: nothing to bind its output to */
}

HD_RESULT hd_videoenc_unbind(HD_OUT_ID out_id)
{
	(void)out_id;
	return HD_ERR_NOT_SUPPORT;
}

/* the channels' paths through the graph, then their stamps and masks on the encoder (as the vendor's) */
HD_RESULT hd_videoenc_start_list(HD_PATH_ID *path_id, UINT num)
{
	HD_PATH_ID *lines;
	UINT i, n = 0;
	HD_RESULT r = HD_OK, ro;

	if (!path_id)
		return HD_ERR_PARAM;
	for (i = 0; i < num; i++) {
		struct hd_enc_cfg *c;

		if (hd_osg_is_path(path_id[i]))
			continue;
		if (!(c = cfg_of(path_id[i], &r)))
			return r;
		if (hd_chip_venc_check_in(c) != HD_OK)
			return HD_ERR_PARAM;
	}
	if (!(lines = malloc((num ? num : 1) * sizeof(*lines))))
		return HD_ERR_NOMEM;
	for (i = 0; i < num; i++)
		if (!hd_osg_is_path(path_id[i]))
			lines[n++] = path_id[i];
	if (n || !num)
		r = hd_bind_start(HD_UNIT_VIDEOENC, lines, n);
	if (r == HD_OK)
		for (i = 0; i < n; i++)
			cfg_of(lines[i], &ro)->out_mode = 0;
	free(lines);
	for (i = 0; i < num && r == HD_OK; i++)
		if (hd_osg_is_path(path_id[i]) && (ro = hd_osg_venc_start(path_id[i], 1)) != HD_OK)
			r = ro;
	return r;
}

HD_RESULT hd_videoenc_stop_list(HD_PATH_ID *path_id, UINT num)
{
	HD_PATH_ID *lines;
	UINT i, n = 0;
	HD_RESULT r = HD_OK, ro;

	if (!path_id)
		return HD_ERR_PARAM;
	if (!(lines = malloc((num ? num : 1) * sizeof(*lines))))
		return HD_ERR_NOMEM;
	for (i = 0; i < num; i++)
		if (!hd_osg_is_path(path_id[i]))
			lines[n++] = path_id[i];
	if (n || !num)
		r = hd_bind_stop(HD_UNIT_VIDEOENC, lines, n);
	free(lines);
	for (i = 0; i < num && r == HD_OK; i++)
		if (hd_osg_is_path(path_id[i]) && (ro = hd_osg_venc_start(path_id[i], 0)) != HD_OK)
			r = ro;
	return r;
}

HD_RESULT hd_videoenc_start(HD_PATH_ID path_id)
{
	return hd_videoenc_start_list(&path_id, 1);
}

HD_RESULT hd_videoenc_stop(HD_PATH_ID path_id)
{
	return hd_videoenc_stop_list(&path_id, 1);
}

/* ---- parameters ---- */

static int qp_ok(UINT8 v)
{
	return v <= 51;
}

/* the vendor library's range checks */
static HD_RESULT check_range(HD_VIDEOENC_PARAM_ID id, const void *p)
{
	switch (id) {
	case HD_VIDEOENC_PARAM_OUT_ENC_PARAM: {
		const HD_VIDEOENC_OUT *o = p;
		const HD_H26X_CONFIG *h = &o->h26x;

		if ((UINT32)o->codec_type > HD_CODEC_TYPE_RAW)
			return HD_ERR_PARAM;
		if (o->codec_type == HD_CODEC_TYPE_JPEG)
			return o->jpeg.image_quality >= 1 && o->jpeg.image_quality <= 100 ? HD_OK : HD_ERR_PARAM;
		if (o->codec_type == HD_CODEC_TYPE_RAW)
			return HD_OK;
		if (h->gop_num > 4096 || h->chrm_qp_idx < -12 || h->chrm_qp_idx > 12 || h->sec_chrm_qp_idx < -12 ||
		    h->sec_chrm_qp_idx > 12 || h->ltr_interval > 4095 || (h->ltr_interval && h->ltr_pre_ref > 1) ||
		    h->gray_en > 1 || h->source_output > 1 || (UINT32)h->svc_layer > HD_SVC_4X)
			return HD_ERR_PARAM;
		if (o->codec_type == HD_CODEC_TYPE_H264)
			return (h->profile == HD_H264E_BASELINE_PROFILE || h->profile == HD_H264E_MAIN_PROFILE ||
				h->profile == HD_H264E_HIGH_PROFILE) && (UINT32)h->entropy_mode <= 1 &&
			       h->level_idc >= HD_H264E_LEVEL_1 && h->level_idc <= HD_H264E_LEVEL_5_1 ? HD_OK : HD_ERR_PARAM;
		if (h->profile != HD_H265E_MAIN_PROFILE || h->entropy_mode != HD_H265E_CABAC_CODING)
			return HD_ERR_PARAM;
		switch ((UINT32)h->level_idc) {
		case 30: case 60: case 63: case 90: case 93: case 120: case 123: case 150: case 153: case 156:
		case 180: case 183: case 186:
			return HD_OK;
		default:
			return HD_ERR_PARAM;
		}
	}
	case HD_VIDEOENC_PARAM_OUT_VUI: {
		const HD_H26XENC_VUI *v = p;

		if (v->vui_en > 1)
			return HD_ERR_PARAM;
		if (v->vui_en && (v->sar_width > 65535 || v->sar_height > 65535 || v->video_format > 7 ||
				  v->color_range > 1 || v->timing_present_flag > 1))
			return HD_ERR_PARAM;
		return HD_OK;
	}
	case HD_VIDEOENC_PARAM_OUT_DEBLOCK: {
		const HD_H26XENC_DEBLOCK *d = p;

		return d->dis_ilf_idc <= 2 && d->db_alpha >= -12 && d->db_alpha <= 12 && d->db_beta >= -12 &&
		       d->db_beta <= 12 ? HD_OK : HD_ERR_PARAM;
	}
	case HD_VIDEOENC_PARAM_OUT_RATE_CONTROL: {
		const HD_H26XENC_RATE_CONTROL *rc = p;
		const HD_H26XENC_CBR *c = &rc->cbr;

		switch (rc->rc_mode) {
		case HD_RC_MODE_FIX_QP:
			return qp_ok(rc->fixqp.fix_i_qp) && qp_ok(rc->fixqp.fix_p_qp) ? HD_OK : HD_ERR_PARAM;
		case HD_RC_MODE_CBR:
		case HD_RC_MODE_VBR:
		case HD_RC_MODE_EVBR:
			if (c->bitrate > 128 * 1024 * 1024 || !qp_ok(c->init_i_qp) || !qp_ok(c->max_i_qp) ||
			    !qp_ok(c->min_i_qp) || !qp_ok(c->init_p_qp) || !qp_ok(c->max_p_qp) || !qp_ok(c->min_p_qp) ||
			    c->static_time > 20 || c->ip_weight < -100 || c->ip_weight > 100)
				return HD_ERR_PARAM;
			if (rc->rc_mode == HD_RC_MODE_VBR && rc->vbr.change_pos > 100)
				return HD_ERR_PARAM;
			if (rc->rc_mode == HD_RC_MODE_EVBR) {
				const HD_H26XENC_EVBR *e = &rc->evbr;

				if (e->key_p_period > 4096 || e->kp_weight < -100 || e->kp_weight > 100 ||
				    e->still_frame_cnd < 1 || e->still_frame_cnd > 4096 || e->motion_ratio_thd < 1 ||
				    e->motion_ratio_thd > 100 || e->motion_aq_str < -15 || e->motion_aq_str > 15 ||
				    e->still_i_qp > 51 || e->still_p_qp > 51 || e->still_kp_qp > 51)
					return HD_ERR_PARAM;
			}
			return HD_OK;
		default:
			return HD_ERR_PARAM;
		}
	}
	case HD_VIDEOENC_PARAM_OUT_USR_QP: {
		const HD_H26XENC_USR_QP *q = p;

		return q->enable <= 1 && (!q->enable || q->qp_map_addr) ? HD_OK : HD_ERR_PARAM;
	}
	case HD_VIDEOENC_PARAM_OUT_SLICE_SPLIT: {
		const HD_H26XENC_SLICE_SPLIT *s = p;

		return s->enable <= 1 && (!s->enable || s->slice_row_num) ? HD_OK : HD_ERR_PARAM;
	}
	case HD_VIDEOENC_PARAM_OUT_ENC_GDR: {
		const HD_H26XENC_GDR *g = p;

		return g->enable <= 1 && (!g->enable || g->number) ? HD_OK : HD_ERR_PARAM;
	}
	case HD_VIDEOENC_PARAM_OUT_ROI: {
		const HD_H26XENC_ROI *roi = p;
		unsigned int i;

		for (i = 0; i < HD_H26XENC_ROI_WIN_COUNT; i++) {
			const HD_H26XENC_ROI_WIN *w = &roi->st_roi[i];

			if (w->enable > 1)
				return HD_ERR_PARAM;
			if (w->enable && ((UINT32)w->mode > HD_VIDEOENC_QPMODE_FIXED_QP ||
					  (w->mode == HD_VIDEOENC_QPMODE_FIXED_QP ? w->qp < 0 || w->qp > 51 :
					   w->qp < -32 || w->qp > 31)))
				return HD_ERR_PARAM;
		}
		return HD_OK;
	}
	case HD_VIDEOENC_PARAM_OUT_ROW_RC: {
		const HD_H26XENC_ROW_RC *r = p;

		if (r->enable > 1)
			return HD_ERR_PARAM;
		if (r->enable && (r->i_qp_range > 15 || r->i_qp_step > 15 || r->p_qp_range > 15 || r->p_qp_step > 15 ||
				  !qp_ok(r->min_i_qp) || !qp_ok(r->max_i_qp) || !qp_ok(r->min_p_qp) ||
				  !qp_ok(r->max_p_qp)))
			return HD_ERR_PARAM;
		return HD_OK;
	}
	case HD_VIDEOENC_PARAM_OUT_AQ: {
		const HD_H26XENC_AQ *a = p;
		unsigned int i;

		if (a->enable > 1)
			return HD_ERR_PARAM;
		if (!a->enable)
			return HD_OK;
		if (a->i_str < 1 || a->i_str > 8 || a->p_str < 1 || a->p_str > 8 || a->max_delta_qp < 0 ||
		    a->max_delta_qp > 15 || a->min_delta_qp < -15 || a->min_delta_qp > 0 || a->depth > 2)
			return HD_ERR_PARAM;
		for (i = 0; i < HD_H26XENC_AQ_MAP_TABLE_NUM; i++)
			if (a->thd_table[i] < -512 || a->thd_table[i] > 511)
				return HD_ERR_PARAM;
		return HD_OK;
	}
	default:
		return HD_OK;
	}
}

/* copies a block; counts a change (the push trigger's param_ver follows it) */
static void store(struct hd_enc_cfg *c, void *dst, const void *src, size_t n, unsigned int bit)
{
	if (memcmp(dst, src, n))
		c->changes++;
	memcpy(dst, src, n);
	c->set |= bit;
}

/* the running encode line of a path */
static int enc_line(HD_PATH_ID path, struct hd_enc_line *el)
{
	unsigned int dev, port;
	struct hd_enc_cfg *c;
	struct hd_line l;
	int gid;

	if (enc_path(path, &dev, &port) != HD_OK || !(c = hd_enc_cfg(dev, port)))
		return -1;
	hd_bind_lock();
	if (hd_bind_running_line(HD_UNIT_VIDEOENC, dev, port, &l, &gid) < 0) {
		hd_bind_unlock();
		return -1;
	}
	hd_bind_unlock();
	el->line_idx = l.idx;
	el->graph_id = gid;
	el->codec = c->out.codec_type;
	return 0;
}

HD_RESULT hd_videoenc_set(HD_PATH_ID path_id, HD_VIDEOENC_PARAM_ID id, VOID *p)
{
	struct hd_enc_cfg *c;
	HD_RESULT r;

	if (!p)
		return HD_ERR_NG;
	if (hd_osg_is_path(path_id))
		return hd_osg_venc_set(path_id, id, p);
	c = cfg_of(path_id, &r);
	if (!c)
		return r;
	if (id == HD_VIDEOENC_PARAM_IN_PALETTE_TABLE)	/* the channel's mask palette */
		return hd_chip_venc_mask_pal(c, p, 1);
	if (check_range(id, p) != HD_OK)
		return HD_ERR_PARAM;
	switch (id) {
	case HD_VIDEOENC_PARAM_PATH_CONFIG:
		store(c, &c->path, p, sizeof(c->path), 0);
		return HD_OK;
	case HD_VIDEOENC_PARAM_IN:
		store(c, &c->in, p, sizeof(c->in), HD_ENC_SET_IN);
		return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_ENC_PARAM: {
		const HD_VIDEOENC_OUT *o = p;
		struct hd_enc_out t = c->out;

#if HD_CHIP == HD_CHIP_NA51068
		/* a union: the codec's part only */
		t.codec_type = o->codec_type;
		if (o->codec_type == HD_CODEC_TYPE_JPEG)
			t.jpeg = o->jpeg;
		else
			t.h26x = o->h26x;
#else
		t.codec_type = o->codec_type;
		t.h26x = o->h26x;
		t.jpeg = o->jpeg;
#endif
		store(c, &c->out, &t, sizeof(c->out), HD_ENC_SET_OUT);
		return HD_OK;
	}
	case HD_VIDEOENC_PARAM_OUT_VUI:
		store(c, &c->vui, p, sizeof(c->vui), HD_ENC_SET_VUI);
		return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_DEBLOCK:
		store(c, &c->deblock, p, sizeof(c->deblock), HD_ENC_SET_DEBLOCK);
		return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_RATE_CONTROL: {
		/* kept in the RATE_CONTROL2 layout, whose fields start the same */
		const HD_H26XENC_RATE_CONTROL *rc = p;
		size_t n = rc->rc_mode == HD_RC_MODE_CBR ? 4 + sizeof(HD_H26XENC_CBR) :
			   rc->rc_mode == HD_RC_MODE_VBR ? 4 + sizeof(HD_H26XENC_VBR) :
			   rc->rc_mode == HD_RC_MODE_FIX_QP ? 4 + sizeof(HD_H26XENC_FIXQP) :
							     4 + sizeof(HD_H26XENC_EVBR);

		memset(&c->rc, 0, sizeof(c->rc));
		memcpy(&c->rc, p, n);
		c->changes++;
		c->set |= HD_ENC_SET_RC;
#if HD_CHIP == HD_CHIP_NA51068
		/*
		 * NA51068's vendor library (no libvendor_media JPEG block) takes
		 * a JPEG line's frame rate and bitrate from the rate control
		 */
		if (rc->rc_mode == HD_RC_MODE_FIX_QP) {
			c->jpeg_rc.frame_rate_base = rc->fixqp.frame_rate_base;
			c->jpeg_rc.frame_rate_incr = rc->fixqp.frame_rate_incr;
		} else {
			c->jpeg_rc.bitrate = rc->cbr.bitrate;
			c->jpeg_rc.frame_rate_base = rc->cbr.frame_rate_base;
			c->jpeg_rc.frame_rate_incr = rc->cbr.frame_rate_incr;
		}
#endif
		return HD_OK;
	}
	case HD_VIDEOENC_PARAM_OUT_RATE_CONTROL2:
		store(c, &c->rc, p, sizeof(c->rc), HD_ENC_SET_RC);
		return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_USR_QP:
		store(c, &c->usr_qp, p, sizeof(c->usr_qp), HD_ENC_SET_USR_QP);
		return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_SLICE_SPLIT:
		store(c, &c->slice, p, sizeof(c->slice), HD_ENC_SET_SLICE);
		return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_ENC_GDR:
		store(c, &c->gdr, p, sizeof(c->gdr), HD_ENC_SET_GDR);
		return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_ROI:
		store(c, &c->roi, p, sizeof(c->roi), HD_ENC_SET_ROI);
		return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_ROW_RC:
		store(c, &c->row_rc, p, sizeof(c->row_rc), HD_ENC_SET_ROW_RC);
		return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_AQ:
		store(c, &c->aq, p, sizeof(c->aq), HD_ENC_SET_AQ);
		return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_REQUEST_IFRAME: {
		struct hd_enc_line el;

		c->req_iframe = *(HD_H26XENC_REQUEST_IFRAME *)p;
		/* a running line: at once, one I frame a request (unbound: nothing to do) */
		if (c->req_iframe.enable && enc_line(path_id, &el) == 0 && hd_chip_venc_keyframe(&el) == HD_OK)
			c->req_iframe.enable = 0;
		return HD_OK;
	}
	default:
		/* BUFINFO, STATUS, stamps and masks, IN_FRC, MIN_COMPRESS_RATIO, FUNC_CONFIG, ENC_PARAM2 */
		return HD_ERR_NG;
	}
}

HD_RESULT hd_videoenc_get(HD_PATH_ID path_id, HD_VIDEOENC_PARAM_ID id, VOID *p)
{
	struct hd_enc_cfg *c;
	HD_RESULT r;

	if (!p)
		return HD_ERR_NG;
	if (id == HD_VIDEOENC_PARAM_DEVCOUNT) {
		((HD_DEVCOUNT *)p)->max_dev_count = 1;
		return HD_OK;
	}
	if (id == HD_VIDEOENC_PARAM_SYSCAPS) {
		HD_VIDEOENC_SYSCAPS *s = p;
		unsigned int i;

		memset(s, 0, sizeof(*s));
		s->dev_id = 0;
		s->max_in_count = HD_VIDEOENC_MAX_IN;
		s->max_out_count = HD_VIDEOENC_MAX_OUT;
		s->dev_caps = HD_CAPS_PATHCONFIG | HD_CAPS_LISTFUNC;
		for (i = 0; i < HD_VIDEOENC_MAX_IN; i++)
			s->in_caps[i] = HD_VIDEO_CAPS_YUV420 | HD_VIDEO_CAPS_YUV422 | HD_VIDEO_CAPS_DIR_ROTATE180 |
					HD_VIDEO_CAPS_DIR_ROTATER | HD_VIDEO_CAPS_DIR_ROTATEL | HD_VIDEO_CAPS_MASK;
		for (i = 0; i < HD_VIDEOENC_MAX_OUT; i++)
			s->out_caps[i] = HD_VIDEOENC_CAPS_JPEG | HD_VIDEOENC_CAPS_H264 | HD_VIDEOENC_CAPS_H265;
		s->max_in_stamp = s->max_in_stamp_ex = s->max_in_mask = s->max_in_mask_ex = 1;
		return HD_OK;
	}
	if (hd_osg_is_path(path_id))
		return hd_osg_venc_get(path_id, id, p);
	c = cfg_of(path_id, &r);
	if (!c)
		return r;
	if (id == HD_VIDEOENC_PARAM_IN_PALETTE_TABLE)
		return hd_chip_venc_mask_pal(c, p, 0);
	switch (id) {
	case HD_VIDEOENC_PARAM_BUFINFO: {
		HD_COMMON_MEM_POOL_INFO pi;
		HD_VIDEOENC_BUFINFO *b = p;

		memset(&pi, 0, sizeof(pi));
		pi.type = HD_COMMON_MEM_ENC_OUT_POOL;
		if (hd_chip_pool_info(&pi) != HD_OK)
			return HD_ERR_NG;
		memset(b, 0, sizeof(*b));
		b->buf_info.phy_addr = pi.start_addr;
		b->buf_info.buf_size = pi.blk_size * pi.blk_cnt;
		return HD_OK;
	}
	case HD_VIDEOENC_PARAM_PATH_CONFIG:	memcpy(p, &c->path, sizeof(c->path)); return HD_OK;
	case HD_VIDEOENC_PARAM_IN:		memcpy(p, &c->in, sizeof(c->in)); return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_ENC_PARAM: {
		HD_VIDEOENC_OUT *o = p;

		memset(o, 0, sizeof(*o));
		o->codec_type = c->out.codec_type;
#if HD_CHIP == HD_CHIP_NA51068
		if (c->out.codec_type == HD_CODEC_TYPE_JPEG)
			o->jpeg = c->out.jpeg;
		else
			o->h26x = c->out.h26x;
#else
		o->h26x = c->out.h26x;
		o->jpeg = c->out.jpeg;
#endif
		return HD_OK;
	}
	case HD_VIDEOENC_PARAM_OUT_VUI:		memcpy(p, &c->vui, sizeof(c->vui)); return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_DEBLOCK:	memcpy(p, &c->deblock, sizeof(c->deblock)); return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_RATE_CONTROL:
		memcpy(p, &c->rc, sizeof(HD_H26XENC_RATE_CONTROL));
		return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_RATE_CONTROL2: memcpy(p, &c->rc, sizeof(c->rc)); return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_USR_QP:	memcpy(p, &c->usr_qp, sizeof(c->usr_qp)); return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_SLICE_SPLIT:	memcpy(p, &c->slice, sizeof(c->slice)); return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_ENC_GDR:	memcpy(p, &c->gdr, sizeof(c->gdr)); return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_ROI:		memcpy(p, &c->roi, sizeof(c->roi)); return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_ROW_RC:	memcpy(p, &c->row_rc, sizeof(c->row_rc)); return HD_OK;
	case HD_VIDEOENC_PARAM_OUT_AQ:		memcpy(p, &c->aq, sizeof(c->aq)); return HD_OK;
	case HD_VIDEOENC_PARAM_STATUS: {
		HD_VIDEOENC_STATUS *st = p;

		memset(st, 0, sizeof(*st));
		return hd_chip_venc_status(c, &st->left_frames, &st->done_frames);
	}
	default:
		return HD_ERR_NG;
	}
}

/* ---- bitstreams ---- */

HD_RESULT hd_videoenc_push_in_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *p_in_video_frame,
				  HD_VIDEOENC_BS *p_user_out_videoenc_bs, INT32 wait_ms)
{
	unsigned int dev, port;
	struct hd_enc_cfg *c;
	struct hd_port *pi;
	HD_RESULT r;

	if (!p_in_video_frame)
		return HD_ERR_PARAM;
	if (wait_ms > 10000 || !p_in_video_frame->phy_addr[0])
		return HD_ERR_NOT_SUPPORT;	/* the vendor's -1 */
	c = cfg_of(path_id, &r);
	if (!c)
		return r;
	enc_path(path_id, &dev, &port);
	/* user push only: an input with something bound to it is fed by the graph */
	hd_bind_lock();
	pi = hd_port_in(HD_UNIT_VIDEOENC, dev, port);
	r = pi && pi->bound_from ? HD_ERR_NOT_SUPPORT : HD_OK;
	hd_bind_unlock();
	if (r != HD_OK)
		return r;
	pthread_mutex_lock(&enc_mutex);
	if (c->push_busy) {
		pthread_mutex_unlock(&enc_mutex);
		return HD_ERR_STATE;
	}
	c->push_busy = 1;
	pthread_mutex_unlock(&enc_mutex);
	p_in_video_frame->reserved[0] = path_id;
	r = hd_chip_venc_check_in(c);
	if (r == HD_OK)
		r = hd_chip_venc_push(c, p_in_video_frame, p_user_out_videoenc_bs);
	c->push_busy = 0;
	return r;
}

HD_RESULT hd_videoenc_pull_out_buf(HD_PATH_ID path_id, HD_VIDEOENC_BS *p_videoenc_bs, INT32 wait_ms)
{
	struct hd_enc_line el;
	struct hd_enc_cfg *c;
	HD_RESULT r;

	if (!p_videoenc_bs)
		return HD_ERR_PARAM;
	c = cfg_of(path_id, &r);
	if (!c)
		return r;
	pthread_mutex_lock(&enc_mutex);
	if (c->pull_busy) {
		pthread_mutex_unlock(&enc_mutex);
		return HD_ERR_STATE;
	}
	c->pull_busy = 1;
	pthread_mutex_unlock(&enc_mutex);
	if (!wait_ms)
		wait_ms = 500;		/* as the vendor library */
	if (enc_line(path_id, &el) == 0) {
		if (c->out_mode == 1) {
			r = HD_ERR_NG;	/* this line's bitstreams go through recv_list */
		} else {
			r = hd_chip_venc_pull(&el, p_videoenc_bs, wait_ms);
			if (r == HD_OK)
				c->out_mode = 2;
		}
	} else {
		r = hd_chip_venc_user_pull(c, p_videoenc_bs, wait_ms);
	}
	c->pull_busy = 0;
	return r;
}

HD_RESULT hd_videoenc_release_out_buf(HD_PATH_ID path_id, HD_VIDEOENC_BS *p_videoenc_bs)
{
	struct hd_enc_cfg *c;
	HD_RESULT r;

	if (!p_videoenc_bs || !p_videoenc_bs->video_pack[0].phy_addr)
		return HD_ERR_PARAM;
	c = cfg_of(path_id, &r);
	if (!c)
		return r;
	r = hd_chip_venc_release(p_videoenc_bs);
	if (r == HD_ERR_NOT_AVAIL) {
		/*
		 * Not a bound line's: a user trigger's bitstream. The buffer this
		 * library took for it (blk 0) goes back to its pool; one the
		 * application gave stays the application's (the vendor library
		 * frees both with the trigger's tag, which ms refuses for pool
		 * blocks, and returns HD_ERR_NOT_AVAIL either way).
		 */
		r = p_videoenc_bs->blk ? HD_OK : hd_chip_venc_free_bs(p_videoenc_bs);
	}
	if (r == HD_OK)
		p_videoenc_bs->video_pack[0].phy_addr = 0;
	return r;
}

HD_RESULT hd_videoenc_poll_list(HD_VIDEOENC_POLL_LIST *p_poll, UINT32 num, INT32 wait_ms)
{
	struct hd_enc_line *el;
	HD_RESULT r;
	UINT32 i;

	if (!p_poll)
		return HD_ERR_PARAM;
	if (num > 64)
		return HD_ERR_NOMEM;
	if (wait_ms < 0)
		wait_ms = 500;
	el = calloc(num ? num : 1, sizeof(*el));
	if (!el)
		return HD_ERR_NOMEM;
	for (i = 0; i < num; i++)
		if (!p_poll[i].path_id || enc_line(p_poll[i].path_id, &el[i]) < 0)
			el[i].graph_id = -1;
	r = hd_chip_venc_poll(el, p_poll, num, wait_ms);
	free(el);
	return r;
}

HD_RESULT hd_videoenc_recv_list(HD_VIDEOENC_RECV_LIST *p_videoenc_list, UINT32 num)
{
	struct hd_enc_line *el;
	HD_RESULT r;
	UINT32 i;

	if (!p_videoenc_list)
		return HD_ERR_PARAM;
	if (num > 64)
		return HD_ERR_NOMEM;
	el = calloc(num ? num : 1, sizeof(*el));
	if (!el)
		return HD_ERR_NOMEM;
	for (i = 0; i < num; i++) {
		HD_VIDEOENC_RECV_LIST *e = &p_videoenc_list[i];
		struct hd_enc_cfg *c;

		el[i].graph_id = -1;
		if (!e->path_id || !e->user_bs.p_user_buf || enc_line(e->path_id, &el[i]) < 0)
			continue;
		c = cfg_of(e->path_id, &r);
		if (c && c->out_mode == 2) {
			free(el);
			return HD_ERR_NG;	/* this line's bitstreams are pulled by address */
		}
		if (c)
			c->out_mode = 1;
	}
	r = hd_chip_venc_recv(el, p_videoenc_list, num);
	free(el);
	return r;
}
