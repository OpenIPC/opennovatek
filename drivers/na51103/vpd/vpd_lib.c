// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd: graph descriptions, em parameters, gs modes, pools, time and
 * user-trigger conversions. No kernel services here; tests/vpd_test.c
 * builds this file on the host.
 */
#ifndef HOST_TEST
#include <linux/kernel.h>
#include <linux/stddef.h>
#include <linux/string.h>
#else
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#endif
#include <nvt_abi.h>
#include "vpd_lib.h"

#define NUL	VPLIB_NULL_VALUE

/* ---- graph description ---- */

static const struct {
	const char *name;
	int size;
} entity_types[VPD_TOTAL_ENTITY_CNT] = {
	[VPD_NONE_ENTITY_TYPE]		= { "none", 0 },
	[VPD_CAP_ENTITY_TYPE]		= { "cap", sizeof(vpd_cap_entity_t) },
	[VPD_DEC_ENTITY_TYPE]		= { "dec", sizeof(vpd_dec_entity_t) },
	[VPD_VPE_1_ENTITY_TYPE]		= { "vpe_1", sizeof(vpd_vpe_1_entity_t) },
	[VPD_VPE_N_ENTITY_TYPE]		= { "vpe_n", -1 },
	[VPD_H26X_ENC_ENTITY_TYPE]	= { "h26xe", sizeof(vpd_h26x_enc_entity_t) },
	[VPD_MJPEGE_ENTITY_TYPE]	= { "mjpege", sizeof(vpd_mjpege_entity_t) },
	[VPD_DISP_ENTITY_TYPE]		= { "disp", sizeof(vpd_disp_entity_t) },
	[VPD_DIN_ENTITY_TYPE]		= { "datain", sizeof(vpd_din_entity_t) },
	[VPD_DOUT_ENTITY_TYPE]		= { "dataout", sizeof(vpd_dout_entity_t) },
	[VPD_AU_GRAB_ENTITY_TYPE]	= { "au_grab", sizeof(vpd_au_grab_entity_t) },
	[VPD_AU_RENDER_ENTITY_TYPE]	= { "au_render", sizeof(vpd_au_render_entity_t) },
	[VPD_OSG_ENTITY_TYPE]		= { "osg", sizeof(vpd_osg_entity_t) },
	[VPD_3DNR_ENTITY_TYPE]		= { "3dnr", 0 },
	[VPD_DI_ENTITY_TYPE]		= { "di", sizeof(vpd_di_entity_t) },
};

int vpd_entity_data_size(unsigned int type)
{
	return type < VPD_TOTAL_ENTITY_CNT ? entity_types[type].size : -1;
}

const char *vpd_entity_type_name(unsigned int type)
{
	return type < VPD_TOTAL_ENTITY_CNT ? entity_types[type].name : "unknown";
}

static unsigned int rd32(const void *base, unsigned int offs)
{
	unsigned int v;

	memcpy(&v, (const char *)base + offs, sizeof(v));
	return v;
}

/* an entity head at offs: inside, right magic, data inside */
static int entity_ok(const void *g, unsigned int len, unsigned int offs)
{
	const vpd_entity_t *e;
	int size;

	if (offs < sizeof(vpd_graph_t) || offs & 3 || offs > len ||
	    len - offs < VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t))
		return 0;
	if (rd32(g, offs) != VPD_ENTITY_MAGIC_NUM)
		return 0;
	e = (const vpd_entity_t *)((const char *)g + offs + VPD_ENTITY_HEAD_LEN);
	size = vpd_entity_data_size(e->type);
	if (size < 0 || e->type == VPD_NONE_ENTITY_TYPE)
		return 0;
	return len - offs - VPD_ENTITY_HEAD_LEN - sizeof(vpd_entity_t) >= (unsigned int)size;
}

int vpd_graph_check(const void *graph, unsigned int len, int max_entities)
{
	const vpd_graph_t *g = graph;
	unsigned int offs, steps;
	int n = 0;

	if (len < sizeof(vpd_graph_t) || (unsigned int)g->len != len ||
	    len > 0x1000000)
		return -1;
	/* entities: a chain of offsets that must move forward */
	for (offs = g->entity_offs; offs; offs = rd32(graph, offs + 4)) {
		if (!entity_ok(graph, len, offs))
			return -2;
		if (++n > max_entities)
			return -5;
		if (rd32(graph, offs + 4) && rd32(graph, offs + 4) <= offs)
			return -2;
	}
	steps = 0;
	for (offs = g->line_offs; offs; offs = rd32(graph, offs + 4)) {
		unsigned int i, nr;

		if (offs < sizeof(vpd_graph_t) || offs & 3 || offs > len - VPD_LINE_HEAD_LEN ||
		    rd32(graph, offs) != VPD_LINE_MAGIC_NUM)
			return -3;
		nr = rd32(graph, offs + 12);
		if (nr > VPD_MAX_LINE_ENTITY_NUM ||
		    offs + VPD_LINE_HEAD_LEN + nr * 8 > len)
			return -3;
		for (i = 0; i < nr; i++) {
			unsigned int in = rd32(graph, offs + VPD_LINE_HEAD_LEN + i * 8);
			unsigned int out = rd32(graph, offs + VPD_LINE_HEAD_LEN + i * 8 + 4);

			if (!entity_ok(graph, len, in) || !entity_ok(graph, len, out))
				return -4;
		}
		if ((rd32(graph, offs + 4) && rd32(graph, offs + 4) <= offs) || ++steps > 4096)
			return -3;
	}
	return n;
}

vpd_entity_t *vpd_graph_next_entity(void *graph, vpd_entity_t *prev)
{
	vpd_graph_t *g = graph;
	unsigned int offs;

	if (!prev)
		offs = g->entity_offs;
	else
		offs = rd32((const char *)prev - 4, 0);	/* the next offset in prev's head */
	if (!offs)
		return NULL;
	return (vpd_entity_t *)((char *)graph + offs + VPD_ENTITY_HEAD_LEN);
}

void *vpd_entity_data(vpd_entity_t *e)
{
	return e + 1;
}

int vpd_graph_next_line(void *graph, struct vpd_line *line, int first)
{
	vpd_graph_t *g = graph;
	unsigned int offs = first ? g->line_offs : line->next_offs;
	unsigned int i;

	if (!offs)
		return 0;
	line->line_idx = rd32(graph, offs + 8);
	line->link_nr = rd32(graph, offs + 12);
	for (i = 0; i < line->link_nr; i++) {
		line->in[i] = (vpd_entity_t *)((char *)graph + VPD_ENTITY_HEAD_LEN +
					       rd32(graph, offs + VPD_LINE_HEAD_LEN + i * 8));
		line->out[i] = (vpd_entity_t *)((char *)graph + VPD_ENTITY_HEAD_LEN +
						rd32(graph, offs + VPD_LINE_HEAD_LEN + i * 8 + 4));
	}
	line->next_offs = rd32(graph, offs + 4);
	return 1;
}

/* ---- em fds ---- */

unsigned int vpd_em_type(unsigned int type)
{
	switch (type) {
	case TYPE_CAPTURE: case TYPE_DECODER: case TYPE_H26X_ENC: case TYPE_JPEG_ENC:
	case TYPE_VPE: case TYPE_OSG: case TYPE_DI:
	case TYPE_DISPLAY0: case TYPE_DISPLAY1: case TYPE_DISPLAY2: case TYPE_DISPLAY3:
	case TYPE_DATAIN: case TYPE_DATAOUT: case TYPE_AU_RENDER: case TYPE_AU_GRAB:
	case TYPE_IVS: case TYPE_3DNR:
		return type;
	}
	return 0;
}

int vpd_fd_slot(unsigned int t, int chip, int engine, int minor)
{
	if (chip < 0 || chip > 3 || engine < 0 || minor < 0)
		return -1;
	switch (t) {
	case TYPE_CAPTURE:
		if (engine > 31 || minor > 7)
			return -1;
		return minor + 8 * (engine + 32 * chip);
	case TYPE_DECODER:
		if (engine > 0 || minor > 127)
			return -1;
		return 1024 + minor + (chip << 7);
	case TYPE_DI:
		if (engine > 0 || minor > 127)
			return -1;
		return 1536 + minor + (chip << 7);
	case TYPE_VPE:
		if (engine > 1 || minor > 255)
			return -1;
		return 2048 + minor + ((engine + 2 * chip) << 8);
	case TYPE_OSG:
		if (engine > 0 || minor > 255)
			return -1;
		return 4096 + minor + (chip << 8);
	case TYPE_DISPLAY0: case TYPE_DISPLAY1: case TYPE_DISPLAY2: case TYPE_DISPLAY3:
		/* engine and minor are not part of a display slot */
		return 5024 + t + 4 * chip;
	case TYPE_DATAIN:
		if (engine > 0 || minor >= 384)
			return -1;
		return 5136 + minor + 384 * chip;
	case TYPE_DATAOUT:
		/* the vendor keeps one range for all chips; single-chip boards only */
		if (engine > 0 || minor >= 512 || chip)
			return -1;
		return 6672 + minor;
	case TYPE_H26X_ENC:
		if (engine > 0 || minor > 127)
			return -1;
		return 7184 + minor + (chip << 7);
	case TYPE_JPEG_ENC:
		if (engine > 0 || minor > 127)
			return -1;
		return 7696 + minor + (chip << 7);
	case TYPE_AU_GRAB:
		if (engine > 4 || minor > 15)
			return -1;
		return 8208 + minor + 16 * (5 * chip + engine);
	case TYPE_AU_RENDER:
		if (engine > 4 || minor > 3)
			return -1;
		return 8528 + minor + 4 * (5 * chip + engine);
	}
	return -1;
}

/* ---- entity data to em parameters ---- */

unsigned int vpd_buf_type(unsigned int fmt)
{
	if ((fmt >= 0x10 && fmt <= 0x15) || (fmt >= 0x20 && fmt <= 0x22) ||
	    (fmt >= 0x31 && fmt <= 0x35) || fmt == 0x90)
		return fmt;
	return 0;
}

unsigned int vpd_pack(unsigned int hi, unsigned int lo)
{
	return (hi << 16) | (lo & 0xffff);
}

static unsigned int mode3(unsigned int v)
{
	return v <= 3 ? v : 0;
}

unsigned int vpd_flip_rotate(unsigned int flip, unsigned int rotate)
{
	return (mode3(flip) << 4) | mode3(rotate);
}

unsigned int vpd_didn(unsigned int di, unsigned int dn, unsigned int shrp, unsigned int false_color)
{
	return (false_color << 12) | ((shrp == 1) << 8) | (mode3(di) << 4) | mode3(dn);
}

static unsigned int cap_feature(unsigned int method, int auto_aspect, int drc, int dma,
				int right_extend, int palette)
{
	unsigned int v;

	if (method >= 2)
		method = method == 2 ? 2 : 3;
	if (drc == (int)NUL || drc > 8)
		drc = 0;
	v = method | (auto_aspect << 4) | (dma << 8) | (drc << 5);
	if (right_extend)
		v |= 0x0a100000 | ((unsigned int)palette << 28);
	return v;
}

static unsigned int vpe_feature(unsigned int seq, int has_palette, unsigned int palette,
				int predict, unsigned int copy_raw, unsigned int dup_region,
				unsigned int combined)
{
	unsigned int v;

	if (seq > 7)
		seq = 0;
	v = seq | ((has_palette ? 1u : 0u) << 8);
	if (has_palette)
		v |= (palette << 12) & 0xff000;
	v |= (unsigned int)(predict == 1) << 20;
	v |= (unsigned int)(copy_raw == 1) << 24;
	v |= (unsigned int)(combined == 1) << 25;
	v |= (dup_region == 1 ? 1u : dup_region == 2 ? 2u : 0u) << 28;
	return v;
}

static unsigned int nul0(unsigned int v)
{
	return v == NUL ? 0 : v;
}

static unsigned int au_enc_type(unsigned int type, unsigned int vch)
{
	return (type > 5 ? 0 : type) | (vch << 16);
}

static int fmt_or_err(unsigned int fmt, struct vpd_em_data *d, unsigned int *out)
{
	*out = vpd_buf_type(fmt);
	if (!*out) {
		d->err = 1;
		return -1;
	}
	return 0;
}

static int build_cap(vpd_entity_t *e, struct vpd_em_data *d)
{
	vpd_cap_entity_t *c = vpd_entity_data(e);
	unsigned int *w = d->w;

	d->vch = c->cap_vch;
	d->pch = c->pch == NUL ? 0 : c->pch;
	w[0] = vpd_pack(e->pool[0].width, e->pool[0].height);	/* pool dim */
	w[1] = d->pch;
	if (fmt_or_err(c->dst_fmt, d, &w[2]))
		return -1;
	w[3] = vpd_pack(c->dst_bg_dim.w, c->dst_bg_dim.h);
	w[4] = vpd_pack(c->dst_rect.x, c->dst_rect.y);
	w[5] = vpd_pack(c->dst_rect.w, c->dst_rect.h);
	w[6] = c->buf_offset;
	w[7] = c->buf_size;
	w[8] = vpd_pack(c->crop_rect.x, c->crop_rect.y);
	w[9] = vpd_pack(c->crop_rect.w, c->crop_rect.h);
	w[10] = vpd_pack(c->src_bg_dim.w, c->src_bg_dim.h);
	w[11] = c->target_fps;
	w[12] = c->fps_ratio;
	w[13] = cap_feature(c->method, c->auto_aspect_ratio, c->drc_mode, c->dma_number,
			    c->is_right_extend, c->pallete_idx);
	w[14] = c->ext_manual_h;
	w[15] = c->ext_manual_v;
	w[16] = vpd_flip_rotate(c->flip_mode, 0);
	w[17] = c->dummy_skip;
	w[18] = c->md_offset;
	return 19;
}

static int build_dec(vpd_entity_t *e, struct vpd_em_data *d)
{
	vpd_dec_entity_t *c = vpd_entity_data(e);
	unsigned int *w = d->w;

	d->vch = c->attr_vch;
	d->pch = c->pch;
	w[0] = c->pch;
	w[1] = vpd_pack(c->dst_pos.x, c->dst_pos.y);
	w[2] = vpd_pack(c->dst_bg_dim.w, c->dst_bg_dim.h);
	if (fmt_or_err(c->dst_fmt, d, &w[5]))
		return -1;
	w[6] = c->yuv_width_threshold;
	w[7] = c->sub_yuv_ratio;
	w[8] = c->max_ref_num;
	w[9] = c->codec_type == 0 ? 145 : c->codec_type == 1 ? 146 : c->codec_type == 2 ? 147 : 144;
	w[10] = c->dec_out_mode | (c->xm_word12 << 8);
	return 12;
}

static int build_vpe(vpd_entity_t *e, struct vpd_em_data *d)
{
	vpd_vpe_1_entity_t *c = vpd_entity_data(e);
	unsigned int *w = d->w;

	if (c->pch == NUL) {
		d->err = 2;
		return -1;
	}
	d->pch = c->pch;
	d->vch = c->attr_vch;
	w[0] = vpd_pack(e->pool[0].width, e->pool[0].height);
	w[1] = 0;
	w[2] = c->pch_count;
	w[3] = c->pch;
	if (c->src_fmt != NUL && fmt_or_err(c->src_fmt, d, &w[4]))
		return -1;
	w[7] = vpd_pack(c->src_bg_dim.w, c->src_bg_dim.h);
	w[8] = c->src_x_offset;
	if (c->src_rect.w != NUL) {
		w[5] = vpd_pack(c->src_rect.x, c->src_rect.y);
		w[6] = vpd_pack(c->src_rect.w, c->src_rect.h);
	} else if (c->crop_rect.w != NUL) {
		/* no source rect: the crop rect and its background */
		w[31] = vpd_pack(c->crop_rect.x, c->crop_rect.y);
		w[32] = vpd_pack(c->crop_rect.w, c->crop_rect.h);
		w[33] = vpd_pack(c->crop_bg_dim.w, c->crop_bg_dim.h);
	}
	if (fmt_or_err(c->dst_fmt, d, &w[9]))
		return -1;
	w[10] = vpd_pack(c->dst_rect.x, c->dst_rect.y);
	w[11] = vpd_pack(c->dst_rect.w, c->dst_rect.h);
	w[12] = vpd_pack(c->dst_bg_dim.w, c->dst_bg_dim.h);
	w[13] = vpd_pack(c->dup_dst_bg_dim.w, c->dup_dst_bg_dim.h);
	if (c->copy_raw_enable == NUL)
		c->copy_raw_enable = 0;
	w[14] = vpe_feature(c->draw_sequence, c->aspect_ratio_palette != NUL,
			    c->aspect_ratio_palette, c->predict_enable, c->copy_raw_enable,
			    c->dup_src_region, c->is_combined_job);
	w[15] = vpd_didn(c->di_mode, c->dn_mode, c->shrp_mode, c->false_color);
	if (c->spnr != NUL && c->tmnr != NUL && c->sharpness != NUL)
		w[16] = c->spnr | (c->tmnr << 8) | (c->sharpness << 16);
	w[18] = vpd_flip_rotate(c->flip_mode, c->rotate_mode);
	w[19] = c->buf_offset;
	w[20] = c->buf_size;
	w[22] = c->sub_ratio_thld;
	w[25] = vpd_pack(c->dst_rect2.x, c->dst_rect2.y);
	w[26] = vpd_pack(c->dst_rect2.w, c->dst_rect2.h);
	w[27] = vpd_pack(c->hole.x, c->hole.y);
	w[28] = vpd_pack(c->hole.w, c->hole.h);
	w[29] = c->cas_scl_ratio;
	w[30] = c->cas_scl_offset;
	if (c->crop_rect2.w != NUL) {
		w[34] = vpd_pack(c->crop_rect2.x, c->crop_rect2.y);
		w[35] = vpd_pack(c->crop_rect2.w, c->crop_rect2.h);
		w[36] = vpd_pack(c->crop_bg_dim2.w, c->crop_bg_dim2.h);
	}
	return 37;
}

static const unsigned char rc_modes[4] = { 1, 2, 3, 4 };	/* CBR VBR FIXQP EVBR */

static unsigned int slice_type(unsigned int t)
{
	switch (t) {
	case 0: case 1: case 2: case 3: case 5: case 6:
		return t;
	}
	return NUL;	/* the vendor forces I */
}

static int build_h26x(vpd_entity_t *e, struct vpd_em_data *d)
{
	vpd_h26x_enc_entity_t *c = vpd_entity_data(e);
	unsigned int *w = d->w;
	unsigned int first;

	d->pch = c->pch == (int)NUL ? 0 : c->pch;
	d->vch = 0;
	w[0] = d->pch;
	if (fmt_or_err(c->src_fmt, d, &w[1]))
		return -1;
	w[2] = vpd_pack(c->src_bg_dim.w, c->src_bg_dim.h);
	w[3] = vpd_pack(c->src_rect.x, c->src_rect.y);
	w[4] = vpd_pack(c->src_rect.w, c->src_rect.h);
	w[7] = c->src_frame_rate;
	w[8] = c->fps_ratio;
	memcpy(&first, &c->hdal_params, sizeof(first));
	if (first) {
		memcpy(&w[24], &c->hdal_params, sizeof(c->hdal_params));
		return 24 + sizeof(c->hdal_params) / 4;
	}
	memset(&w[24], 0, sizeof(c->hdal_params));
	w[5] = (c->enc_type != 1) | ((unsigned int)(c->enable_source_out == 1) << 8) |
	       (nul0(c->slice_number) << 12);
	w[6] = c->idr_interval.idr_period | (c->idr_interval.svc_layer << 16) |
	       (c->idr_interval.ltr_period << 20);
	if (c->rc_mode > 3) {
		d->err = 4;
		return -1;
	}
	w[9] = rc_modes[c->rc_mode];
	w[10] = c->rc_feature.static_time | (c->rc_feature.change_pos << 8) |
		(c->rc_feature.still_frame_cnt << 16);
	w[11] = c->i_qp.init_val | (c->i_qp.min_val << 8) | (c->i_qp.max_val << 16);
	w[12] = c->p_qp.init_val | (c->p_qp.min_val << 8) | (c->p_qp.max_val << 16);
	w[13] = c->bitrate;
	w[14] = nul0(c->vui_format.matrix_coefficient) | (nul0(c->vui_format.transfer_character) << 8) |
		(nul0(c->vui_format.colour_primary) << 16) | (nul0(c->vui_format.video_format) << 24) |
		0x10000000 | ((unsigned int)(c->vui_format.is_enc_frame_rate != 0) << 29);
	w[15] = nul0(c->vui_sar.width) | (nul0(c->vui_sar.height) << 8);
	w[16] = vpd_didn(c->di_mode, c->dn_mode, c->shrp_mode, 0);
	w[17] = slice_type(c->slice_type);
	w[18] = c->profile.type_value | (c->profile.level_value << 8) |
		(c->profile.coding_symbol_value << 16);
	w[19] = c->checksum_type_value;
	w[20] = vpd_flip_rotate(0, c->rotate_mode);
	w[21] = c->qp_offset.ip_weight | (c->qp_offset.kp_weight << 8) |
		(c->qp_offset.raw_rc_range << 16) | (c->qp_offset.raw_rc_step << 20) |
		(c->qp_offset.raw_rc_enable << 24) | (c->qp_offset.motion_aq_enable << 25) |
		(c->qp_offset.motion_aq_strength << 26);
	w[22] = c->aq.aq_enable | (c->aq.i_strength << 4) | (c->aq.p_strength << 8) |
		(c->aq.max_qp << 12) | (c->aq.min_qp << 20);
	w[23] = c->evbr_qp.i_frame_qp | (c->evbr_qp.kp_frame_qp << 8) |
		(c->evbr_qp.p_frame_qp << 16) | (c->evbr_qp.motion_ratio_threshold << 24);
	return 24 + sizeof(c->hdal_params) / 4;
}

static int build_mjpege(vpd_entity_t *e, struct vpd_em_data *d)
{
	vpd_mjpege_entity_t *c = vpd_entity_data(e);
	unsigned int *w = d->w;

	d->pch = c->pch == (int)NUL ? 0 : c->pch;
	d->vch = 0;
	w[0] = d->pch;
	if (fmt_or_err(c->src_fmt, d, &w[1]))
		return -1;
	w[2] = vpd_pack(c->src_bg_dim.w, c->src_bg_dim.h);
	w[3] = vpd_pack(c->src_rect.x, c->src_rect.y);
	w[4] = vpd_pack(c->src_rect.w, c->src_rect.h);
	w[5] = 1;
	w[6] = c->restart_interval;
	w[7] = vpd_flip_rotate(0, c->rotate_mode);
	w[8] = c->rc.vbr_mode;
	w[9] = c->rc.bitrate;
	w[10] = c->rc.quality;
	w[11] = c->rc.min_qp;
	w[12] = c->rc.max_qp;
	w[13] = c->rc.frame_rate_base;
	w[14] = c->rc.frame_rate_incr;
	return 15;
}

static int build_disp(vpd_entity_t *e, struct vpd_em_data *d)
{
	vpd_disp_entity_t *c = vpd_entity_data(e);
	unsigned int *w = d->w;

	if ((unsigned int)c->lcd_vch > 5 || (vpd_em_type((unsigned int)e->sn >> 24) & 0xf0) != 0x60) {
		d->err = 3;
		return -1;
	}
	d->vch = c->lcd_vch;
	d->pch = 0;
	w[0] = vpd_pack(c->src_bg_dim.w, c->src_bg_dim.h);
	w[1] = vpd_pack(c->src_rect.w, c->src_rect.h);
	w[2] = vpd_pack(c->src_rect.x, c->src_rect.y);
	w[3] = vpd_pack(c->disp1_rect.w, c->disp1_rect.h);
	w[4] = vpd_pack(c->disp1_rect.x, c->disp1_rect.y);
	if (fmt_or_err(c->src_fmt, d, &w[5]))
		return -1;
	w[6] = c->src_frame_rate;
	w[7] = c->feature;
	return 8;
}

static int build_din(vpd_entity_t *e, struct vpd_em_data *d)
{
	vpd_din_entity_t *c = vpd_entity_data(e);
	unsigned int *w = d->w;

	d->pch = c->pch;
	d->vch = c->attr_vch;
	w[0] = c->pch;
	w[1] = c->is_audio ? 5 : 0;
	w[2] = vpd_pack(c->dim.w, c->dim.h);
	w[3] = vpd_pack(c->buf_dim.w, c->buf_dim.h);	/* em: bg_dim */
	if (fmt_or_err(c->fmt, d, &w[4]))
		return -1;
	w[5] = c->side_info_offset;
	w[6] = c->side_info_size;
	return 7;
}

static int build_dout(vpd_entity_t *e, struct vpd_em_data *d)
{
	vpd_dout_entity_t *c = vpd_entity_data(e);
	unsigned int *w = d->w;
	unsigned int num = c->fps_ratio >> 16, den = c->fps_ratio & 0xffff;

	d->vch = c->id;
	d->pch = 0;
	w[0] = c->id;
	if (!den)
		w[3] = 0;
	else if (den <= c->src_frame_rate * num)
		w[3] = c->src_frame_rate * num / den;
	else
		w[3] = 1;
	if (c->is_raw_out == 1) {
		w[1] = 6;
		w[2] = c->raw_out_size;
		w[4] = c->md_offset;
	}
	return 5;
}

static int build_au_grab(vpd_entity_t *e, struct vpd_em_data *d)
{
	vpd_au_grab_entity_t *c = vpd_entity_data(e);
	unsigned int *w = d->w;
	unsigned int max_pch = 0;
	int i;

	if (c->pch_count < 0 || c->pch_count > VPD_MAX_PCH_COUNT) {
		d->err = 2;
		return -1;
	}
	d->vch = c->ch_bmp;
	d->pch = 0;
	w[0] = 0;
	w[1] = c->sample_rate;
	w[2] = c->sample_bits;
	w[3] = c->tracks;
	w[4] = c->ch_bmp;
	w[5] = c->ch_bmp2;
	w[7] = c->frame_samples;
	for (i = 0; i < c->pch_count && 8 + 6 * i + 5 < VPD_EM_DATA_WORDS; i++) {
		unsigned int *o = &w[8 + 6 * i];
		unsigned int len = c->pch_param[i].buf_size;

		o[0] = c->pch_param[i].pch;
		if (o[0] > max_pch)
			max_pch = o[0];
		o[1] = au_enc_type(c->pch_param[i].enc_type, c->pch_param[i].vch);
		o[2] = c->pch_param[i].bitrate;
		o[3] = c->pch_param[i].buf_offset;
		o[4] = len;
		if (len > 0xffff)
			len = 0xffff;
		o[5] = (c->pch_param[i].enc_type > 5 ? 0 : c->pch_param[i].enc_type) |
		       (c->pch_param[i].vch << 4) | (len << 16);
	}
	w[6] = max_pch;
	return 8 + 6 * i;
}

static int build_au_render(vpd_entity_t *e, struct vpd_em_data *d)
{
	vpd_au_render_entity_t *c = vpd_entity_data(e);
	unsigned int *w = d->w;

	d->vch = c->ch_bmp;
	d->pch = 0;
	w[0] = c->sample_rate;
	w[1] = c->sample_bits;
	w[2] = c->tracks;
	w[3] = au_enc_type(c->encode_type, 0);
	w[4] = c->ch_bmp;
	w[5] = c->ch_bmp2;
	w[7] = c->block_size;
	w[8] = 100;
	return 9;
}

static int build_osg(vpd_entity_t *e, struct vpd_em_data *d)
{
	vpd_osg_entity_t *c = vpd_entity_data(e);
	unsigned int *w = d->w;

	d->vch = -1;	/* not registered by the vendor */
	d->pch = -1;
	w[0] = vpd_pack(c->src_bg_dim.w, c->src_bg_dim.h);
	if (fmt_or_err(c->src_fmt, d, &w[1]))
		return -1;
	w[2] = c->osg_param_1 >> 30;
	return 3;
}

static int build_3dnr(vpd_entity_t *e, struct vpd_em_data *d)
{
	d->vch = -1;
	d->pch = -1;
	d->w[0] = vpd_pack(e->pool[0].width, e->pool[0].height);
	d->w[1] = 32;
	return 2;
}

static int build_di(vpd_entity_t *e, struct vpd_em_data *d)
{
	vpd_di_entity_t *c = vpd_entity_data(e);
	unsigned int *w = d->w;

	d->pch = c->pch;
	d->vch = c->attr_vch;
	w[0] = vpd_pack(c->dst_dim.w, c->dst_dim.h);
	w[1] = c->pch;
	w[2] = c->pch;
	w[3] = c->pch;
	if (fmt_or_err(c->src_fmt, d, &w[4]))
		return -1;
	w[5] = vpd_pack(c->src_dim.w, c->src_dim.h);
	w[6] = w[5];
	if (fmt_or_err(c->dst_fmt, d, &w[7]))
		return -1;
	w[8] = vpd_pack(c->dst_dim.w, c->dst_dim.h);
	w[9] = w[8];
	w[10] = vpd_didn(c->di_mode, c->dn_mode, 0, 0);
	return 11;
}

int vpd_build_em_data(vpd_entity_t *e, struct vpd_em_data *d)
{
	memset(d->w, 0xfe, sizeof(d->w));
	d->err = 0;
	d->pch = 0;
	d->vch = 0;
	switch (e->type) {
	case VPD_CAP_ENTITY_TYPE:	return build_cap(e, d);
	case VPD_DEC_ENTITY_TYPE:	return build_dec(e, d);
	case VPD_VPE_1_ENTITY_TYPE:	return build_vpe(e, d);
	case VPD_H26X_ENC_ENTITY_TYPE:	return build_h26x(e, d);
	case VPD_MJPEGE_ENTITY_TYPE:	return build_mjpege(e, d);
	case VPD_DISP_ENTITY_TYPE:	return build_disp(e, d);
	case VPD_DIN_ENTITY_TYPE:	return build_din(e, d);
	case VPD_DOUT_ENTITY_TYPE:	return build_dout(e, d);
	case VPD_AU_GRAB_ENTITY_TYPE:	return build_au_grab(e, d);
	case VPD_AU_RENDER_ENTITY_TYPE:	return build_au_render(e, d);
	case VPD_OSG_ENTITY_TYPE:	return build_osg(e, d);
	case VPD_3DNR_ENTITY_TYPE:	return build_3dnr(e, d);
	case VPD_DI_ENTITY_TYPE:	return build_di(e, d);
	}
	d->err = 5;
	return -1;
}

/* ---- entity features to gs ---- */

int vpd_reference_clock_fps(vpd_entity_t *e)
{
	if (e->type == VPD_DISP_ENTITY_TYPE)
		return (int)((vpd_disp_entity_t *)vpd_entity_data(e))->src_frame_rate;
	if (e->type == VPD_DOUT_ENTITY_TYPE)
		return (int)((vpd_dout_entity_t *)vpd_entity_data(e))->src_frame_rate;
	return 0;
}

int vpd_feature_modes(int f, struct vpd_gs_mode *m)
{
	int n = 0;

#define ADD(flag, mode_, v) do { \
	if (f & (flag)) { m[n].mode = (mode_); m[n].value1 = (v); n++; } \
} while (0)
	ADD(VPD_FLAG_DONT_CARE_CB_FAIL, MODE_DO_NOT_CARE_CALLBACK_FAIL, 1);
	ADD(VPD_FLAG_HIGH_PRIORITY, MODE_JOB_FLOW_PRIORITY, PRIO_HIGH);
	ADD(VPD_FLAG_STOP_WHEN_APPLY, MODE_DIR_STOP_WHEN_APPLY, 1);
	ADD(VPD_FLAG_FLOW_BY_TICK, MODE_FLOW_BY_TICK, 1);
	ADD(VPD_FLAG_ONE_BY_TICK, MODE_TICK_ONE_JOB, 1);
	ADD(VPD_FLAG_NO_PUTJOB, MODE_ENODE_STATUS, ENODE_NO_PJ);
	ADD(VPD_FLAG_ENODE_ENABLE, MODE_ENODE_STATUS, ENODE_ENABLE);
	ADD(VPD_FLAG_NON_BLOCK, MODE_ENTITY_NON_BLOCKING, 1);
	ADD(VPD_FLAG_DIR_CB, MODE_ENODE_STATUS, ENODE_DIRECT_CB);
	ADD(VPD_FLAG_NEED_INBUF, MODE_NEED_INBUF, 1);
	ADD(VPD_FLAG_JOB_SEQUENCE_FIRST, MODE_JOB_SEQUENCE, 1);
	ADD(VPD_FLAG_JOB_SEQUENCE_LAST, MODE_JOB_SEQUENCE, 0);
	ADD(VPD_FLAG_LOW_FRAMERATE, MODE_LOW_FRAMERATE, 1);
	ADD(VPD_FLAG_NEED_TWO_JOB, MODE_NEED_TWO_JOB, 1);
#undef ADD
	return n;
}

int vpd_feature_on_link(unsigned int type, int as_out)
{
	if (as_out)
		return type == VPD_DISP_ENTITY_TYPE || type == VPD_DOUT_ENTITY_TYPE ||
		       type == VPD_AU_RENDER_ENTITY_TYPE;
	return type < VPD_TOTAL_ENTITY_CNT && type != VPD_NONE_ENTITY_TYPE &&
	       type != VPD_VPE_N_ENTITY_TYPE && type != VPD_DISP_ENTITY_TYPE &&
	       type != VPD_AU_RENDER_ENTITY_TYPE;
}

int vpd_group_priority(vpd_entity_t *e)
{
	if (e->type == VPD_CAP_ENTITY_TYPE)
		return ((vpd_cap_entity_t *)vpd_entity_data(e))->cap_vch;
	if (e->type == VPD_VPE_1_ENTITY_TYPE)
		return (int)ENTITY_LOWEST_PRIORITY;
	return 0;
}

/* ---- pools ---- */

static const char *const pool_names[VPD_POOL_TYPE_COUNT] = {
	"disp0_in", "disp1_in", "disp2_in", "disp3_in", "disp4_in", "disp5_in",
	"disp0_cap_out", "disp1_cap_out", "disp2_cap_out", "disp3_cap_out",
	"disp4_cap_out", "disp5_cap_out",
	"disp0_enc_scl_out", "disp1_enc_scl_out", "disp2_enc_scl_out", "disp3_enc_scl_out",
	"disp4_enc_scl_out", "disp5_enc_scl_out",
	"disp0_enc_out", "disp1_enc_out", "disp2_enc_out", "disp3_enc_out",
	"disp4_enc_out", "disp5_enc_out",
	"disp_dec_in", "disp_dec_out", "disp_dec_out_ratio",
	"enc_cap_out", "enc_scl_out", "enc_out", "flow_md",
	"au_enc_au_grab_out", "au_dec_au_render_in", "common", "user_blk", "end",
};

const char *vpd_pool_name(unsigned int type)
{
	return type < VPD_POOL_TYPE_COUNT ? pool_names[type] : "user";
}

/*
 * The user pool types libhdal names itself (get_pool_name_by_type in the
 * AHB80N04R-MH-V3 App: 103 "osg", 106 "cnn", any other "Pool_type_<t>")
 * and then looks up as "<name>_ddr<n>" when it takes a block: the OSG
 * stamps' pool is HD_COMMON_MEM_OSG_POOL, 103.
 */
const char *vpd_user_pool_name(unsigned int type)
{
	switch (type) {
	case 103:	return "osg";
	case 106:	return "cnn";
	}
	return NULL;
}

int vpd_pool_is_variable(unsigned int t)
{
	return (t >= 18 && t <= 23) || t == 24 || t == 29;
}

void vpd_pool_option(unsigned int t, int quiet, int *option, int *flag)
{
	int q = quiet ? 0 : 2;

	*option = 0;
	if (t <= 5) {
		*option = 2;
		*flag = q | 0x14;
	} else if (t <= 11) {
		*flag = q | 0x18;
	} else if (t <= 17) {
		*flag = 0;
	} else if (t <= 23 || (t >= 30 && t <= 34)) {
		*flag = 32;
	} else if (t == 24 || t == 28 || t == 29) {
		*flag = 40;
	} else if (t == 25 || t == 26) {
		*flag = 8;
	} else if (t == 27) {
		*flag = q | 0x20;
	} else {
		*flag = 32;
	}
}

int vpd_pool_members(const vpd_pool_size_info_t *p, unsigned int *types)
{
	int n = 1, i;

	if (!p->size || !p->add_to_ms)
		return 0;
	if (p->ddr_id >= VPD_MAX_DDR_NUM)
		return -1;
	types[0] = p->type;
	if (p->type <= 0x22)
		for (i = 0; i < VPD_SHARED_POOL_NUM; i++)
			if (p->shared_pool[i] != VPD_END_POOL)
				types[n++] = p->shared_pool[i];
	return n;
}

/* ---- notifications ---- */

int vpd_notify_info_type(int n)
{
	/* VG_SIGNAL_LOSS .. VG_AUDIO_BUFFER_OVERRUN -> SIGNAL_LOSS .. AU_BUF_OVERRUN */
	if (n >= VG_SIGNAL_LOSS && n <= VG_AUDIO_BUFFER_OVERRUN)
		return n + 2;
	return 0;
}

unsigned int vpd_entity_type_of_em(unsigned int t)
{
	switch (t) {
	case TYPE_CAPTURE:	return VPD_CAP_ENTITY_TYPE;
	case TYPE_DECODER:	return VPD_DEC_ENTITY_TYPE;
	case TYPE_VPE:		return VPD_VPE_1_ENTITY_TYPE;
	case TYPE_H26X_ENC:	return VPD_H26X_ENC_ENTITY_TYPE;
	case TYPE_JPEG_ENC:	return VPD_MJPEGE_ENTITY_TYPE;
	case TYPE_DATAIN:	return VPD_DIN_ENTITY_TYPE;
	case TYPE_DATAOUT:	return VPD_DOUT_ENTITY_TYPE;
	case TYPE_AU_GRAB:	return VPD_AU_GRAB_ENTITY_TYPE;
	case TYPE_AU_RENDER:	return VPD_AU_RENDER_ENTITY_TYPE;
	case TYPE_OSG:		return VPD_OSG_ENTITY_TYPE;
	case TYPE_3DNR:		return VPD_3DNR_ENTITY_TYPE;
	case TYPE_DI:		return VPD_DI_ENTITY_TYPE;
	}
	if ((t & 0xf0) == 0x60)
		return VPD_DISP_ENTITY_TYPE;
	return VPD_NONE_ENTITY_TYPE;
}

/* ---- time ---- */

unsigned long long vplib_timeval_to_jiffies(vplibTimeval_t *tv)
{
	return 1000ULL * tv->tv_sec + tv->tv_usec / 1000;
}

/*
 * Advances *last to the next frame time not before *cur on a grid of
 * frame_us microseconds: when last is unset (0) or more than an hour
 * behind, it restarts two frames after cur. -1 when cur is more than ten
 * minutes behind last (a time jump back).
 */
int vplib_get_din_timestamp(vplibTimeval_t *last, vplibTimeval_t *cur, int frame_time)
{
	unsigned int frame_us = (unsigned int)frame_time;
	unsigned int sec, usec, t;

	if (!frame_us)
		return -1;
	if (cur->tv_sec > last->tv_sec) {
		unsigned int d = cur->tv_usec + 1000000 - last->tv_usec;

		sec = cur->tv_sec - 1 - last->tv_sec + d / 1000000;
		usec = d % 1000000;
		if (!last->tv_sec && !last->tv_usec)
			goto restart;
		if (sec > 3600)
			goto restart;
	} else if (cur->tv_sec == last->tv_sec) {
		sec = 0;
		usec = cur->tv_usec >= last->tv_usec ? cur->tv_usec - last->tv_usec : 0;
		if (!last->tv_sec && !last->tv_usec)
			goto restart;
	} else {
		if (last->tv_sec - cur->tv_sec > 600)
			return -1;
		sec = 0;
		usec = 0;
		if (!last->tv_sec && !last->tv_usec)
			goto restart;
	}
	/* whole frames elapsed (at least one) */
	t = usec + 1000000 * sec;
	t -= t % frame_us;
	t = (t ? t : frame_us) + last->tv_usec;
	last->tv_sec += t / 1000000;
	last->tv_usec = t % 1000000;
	return 0;
restart:
	t = frame_us * (cur->tv_usec / frame_us + 2);
	last->tv_sec = cur->tv_sec + t / 1000000;
	last->tv_usec = t % 1000000;
	return 0;
}

/* ---- user triggers ---- */

void vpd_usr_capture_args(const usr_proc_trigger_capture_t *t, usr_param_cap_src_t *src,
			  usr_param_cap_dst_t *dst, usr_param_cap_t *cap)
{
	memset(src, 0, sizeof(*src));
	memset(dst, 0, sizeof(*dst));
	memset(cap, 0, sizeof(*cap));
	src->bg_dim = t->src_bg_dim;
	dst->bg_dim = t->dst_bg_dim;
	if (t->scale.enable) {
		src->rect = t->scale.src_crop;
		dst->rect = t->scale.dst_rect;
	} else {
		src->rect.w = t->src_bg_dim.w;
		src->rect.h = t->src_bg_dim.h;
		dst->rect.w = t->out_frame_info.dim.w;
		dst->rect.h = t->out_frame_info.dim.h;
	}
	dst->type = t->out_frame_info.type;
	dst->flip_mode = t->flip_mode;
	if (t->ext_manual_h < t->dst_bg_dim.w)
		dst->ext_manual_h = t->ext_manual_h;
	if (t->ext_manual_v < t->dst_bg_dim.h)
		dst->ext_manual_v = t->ext_manual_v;
	dst->cap_method = t->cap_method;
	cap->cap_ch = t->info.ch;
	cap->cap_path = t->info.path;
	cap->frame_rate = t->info.frame_rate;
}

void vpd_usr_vpe_param(const usr_proc_trigger_vpe_t *t, usr_param_vpe_t *p)
{
	memset(p, 0, sizeof(*p));
	p->src_rect = t->scale.src_rect;
	p->dst_rect = t->scale.dst_rect;
	if (t->transform.enable) {
		p->flip_mode = t->transform.flip_mode;
		p->rotate_mode = t->transform.rotate_mode;
	}
	if (t->quality.enable) {
		p->di_mode = t->quality.di_mode;
		p->dn_mode = t->quality.dn_mode;
		p->shrp_mode = t->quality.shrp_mode;
		p->false_color = t->quality.false_color;
	}
	p->uv_swap = t->uv_swap;
	p->sub_ratio_thld = t->sub_ratio_thld;
	p->side_info_ofs = t->side_info_ofs;
	p->side_info_size = t->side_info_size;
#if NVT_ABI_64
	/* v2.136: a slice count, sent to the scaler as [15:0] with bit 31 set */
	if (t->vpe_slice != VPLIB_NULL_VALUE)
		p->vpe_slice = (t->vpe_slice & 0xffff) | 0x80000000u;
#endif
}

void vpd_usr_decode_info(const usr_proc_trigger_decode_t *t, usr_video_frame_info_t *i)
{
	usr_video_frame_info_t fv, *f = &fv;
	unsigned int c;

	/* the trigger structures are packed (4-byte aligned members): copy out */
	memcpy(&fv, (const char *)t + offsetof(usr_proc_trigger_decode_t, decoded_out_frame_info),
	       sizeof(fv));
	c = f->src_fmt;
	memset(i, 0, sizeof(*i));
	i->type = f->type;
	i->dim = f->dim;
	i->poc_info = f->poc_info;
	i->src_fmt = c == 0 ? 145 : c == 1 ? 146 : c == 2 ? 147 : 144;
	i->timestamp = f->timestamp;
	i->sub_yuv_ratio = f->sub_yuv_ratio;
	i->pathid = f->pathid;
	i->dec_out_mode = f->dec_out_mode;
	i->max_ref_num = f->max_ref_num;
}

void vpd_usr_h26x_param(usr_proc_trigger_adv_encode_t *t, usr_video_adv_h26xenc_param_t *p)
{
	h26x_param_set *h = (h26x_param_set *)((char *)t +
					      offsetof(usr_proc_trigger_adv_encode_t, h26x));
	unsigned int m = h->update_mask;

	memset(p, 0, sizeof(*p));
	memcpy(&p->in_frame_info, (char *)t + offsetof(usr_proc_trigger_adv_encode_t, in_frame_info),
	       sizeof(p->in_frame_info));
	p->enc_type = t->enc_type;
	p->slice_type = (usr_slice_type_t)-1;
	p->force_keyframe = t->force_keyframe;
#define PARAM(bit, field, member) do { \
	if (m & (bit)) \
		p->params.field = &h->member; \
} while (0)
	PARAM(H26X_UPD_ENC_BUF_PARAM, p_enc_buf_param, enc_buf_param);
	PARAM(H26X_UPD_FEATURE, p_enc_feature, enc_feature);
	PARAM(H26X_UPD_VUI, p_vui, vui);
	PARAM(H26X_UPD_DEBLOCK, p_deblock, deblock);
	PARAM(H26X_UPD_RATE_CONTROL, p_rate_control, rate_control);
	PARAM(H26X_UPD_USR_QP, p_usr_qp, usr_qp);
	PARAM(H26X_UPD_SLICE_SPLIT, p_slice_split, slice_split);
	PARAM(H26X_UPD_GDR, p_gdr, gdr);
	PARAM(H26X_UPD_ROI, p_roi, roi);
	PARAM(H26X_UPD_ROW_RC, p_row_rc, row_rc);
	PARAM(H26X_UPD_AQ, p_aq, aq);
	PARAM(H26X_UPD_LPM, p_lpm, lpm);
	PARAM(H26X_UPD_RND, p_rnd, rnd);
	PARAM(H26X_UPD_MOTION_AQ, p_motion_aq, motion_aq);
#undef PARAM
	/* mask/osg windows and tmnr are not in this build's parameter set */
	p->param_ver = h->param_ver;
}

void vpd_usr_jpeg_param(const usr_proc_trigger_adv_encode_t *t, usr_video_jpeg_encode_param_t *p)
{
	memset(p, 0, sizeof(*p));
	memcpy(&p->in_frame_info,
	       (const char *)t + offsetof(usr_proc_trigger_adv_encode_t, in_frame_info),
	       sizeof(p->in_frame_info));
	p->enc_type = VPUSR_ENC_TYPE_JPEG;
	memcpy(&p->fps_ratio, &t->jpeg_fps_ratio, sizeof(p->fps_ratio));
	p->jpeg = t->jpeg.param;
}

int vpd_cb_info_size(int type)
{
	switch (type) {
	case VPD_CB_CAP:	return sizeof(usr_cap_cb_info);
	case VPD_CB_VPE:	return sizeof(usr_vpe_cb_info);
	case VPD_CB_DEC:	return sizeof(usr_dec_cb_info);
	case VPD_CB_ENC:	return sizeof(usr_enc_cb_info);
	case VPD_CB_OSG:	return sizeof(usr_osg_cb_info);
	case VPD_CB_LCD:	return sizeof(usr_lcd_cb_info);
	case VPD_CB_AU_GRAB:	return sizeof(usr_au_grab_cb_info);
	case VPD_CB_AU_RENDER:	return sizeof(usr_au_render_cb_info);
	}
	return -1;
}

int vpd_usr_recv_fill(int type, const void *info, unsigned long user, void *out)
{
	switch (type) {
	case VPD_CB_CAP: {
		const usr_cap_cb_info *i = info;
		usr_proc_cap_cb_info_t *o = out;

		o->fd = i->fd;
		o->status = i->status;
		o->timestamp = i->timestamp;
		o->addr_pa = i->out_addr_pa;
		o->out_w = i->out_w;
		o->out_h = i->out_h;
		o->out_fmt = i->out_fmt;
		o->p_user_data = user;
		return sizeof(*o);
	}
	case VPD_CB_VPE: {
		const usr_vpe_cb_info *i = info;
		usr_proc_vpe_cb_info_t *o = out;

		o->fd = i->fd;
		o->ddr_id = i->ddr_id;
		o->addr_pa = i->out_addr_pa;
		o->status = i->status;
		o->p_user_data = user;
		return sizeof(*o);
	}
	case VPD_CB_DEC: {
		const usr_dec_cb_info *i = info;
		usr_proc_dec_cb_info_t *o = out;

		o->fd = i->fd;
		o->status = i->status;
		o->dim = i->dim;
		o->dim2 = i->dim2;
		o->bg_dim = i->bg_dim;
		o->bg_dim2 = i->bg_dim2;
		o->buf_type = i->buf_type;
		o->buf_type2 = i->buf_type2;
		o->addr_pa = i->out_addr_pa;
		o->addr_pa2 = i->out_addr_pa2;
		o->poc_info = i->poc_info;
		o->ddr_id = i->ddr_id;
		o->p_user_data = user;
		o->timestamp = i->timestamp;
		return sizeof(*o);
	}
	case VPD_CB_ENC: {
		const usr_enc_cb_info *i = info;
		usr_proc_adv_enc_cb_info_t *o = out;

		o->fd = i->fd;
		o->status = i->status;
		o->addr_pa = i->bs_addr_pa;
		o->bs_info = i->bs_info;
		o->ddr_id = i->bs_ddr_id;
		o->bs_len = i->bs_len;
		o->p_user_data = user;
		o->qp = i->qp;
		o->evbr_state = i->evbr_state;
		o->frame_type = i->frame_type;
		o->slice_type = i->slice_type;
		memcpy(o->stats, &i->sps_offset, sizeof(o->stats));
		o->motion_ratio = i->motion_ratio;
		o->timestamp = i->timestamp;
		return sizeof(*o);
	}
	case VPD_CB_OSG: {
		const usr_osg_cb_info *i = info;
		usr_proc_osg_cb_info_t *o = out;

		o->fd = i->fd;
		o->addr_pa = i->out_addr_pa;
		o->status = i->status;
		o->p_user_data = user;
		return sizeof(*o);
	}
	case VPD_CB_LCD: {
		const usr_lcd_cb_info *i = info;
		usr_proc_lcd_cb_info_t *o = out;

		o->fd = i->fd;
		o->addr_pa = i->out_addr_pa;
		o->ddr_id = i->ddr_id;
		o->status = i->status;
		o->p_user_data = user;
		return sizeof(*o);
	}
	case VPD_CB_AU_GRAB: {
		const usr_au_grab_cb_info *i = info;
		usr_proc_au_grab_cb_info_t *o = out;
		int c;

		o->fd = i->fd;
		o->status = i->status;
		o->timestamp = i->timestamp;
		for (c = 0; c < USR_AU_GRAB_MAX_CH_COUNT; c++) {
			o->ch[c].offset = i->ch[c].offset;
			o->ch[c].size = i->ch[c].size;
		}
		o->p_user_data = user;
		return sizeof(*o);
	}
	case VPD_CB_AU_RENDER: {
		const usr_au_render_cb_info *i = info;
		usr_proc_au_render_cb_info_t *o = out;

		o->fd = i->fd;
		o->status = i->status;
		o->p_user_data = user;
		return sizeof(*o);
	}
	}
	return -1;
}

/* ---- dataout bitstreams ---- */

/*
 * The codec of the HDAL parameter set at addr (the encoder's
 * h26x_param_addr, a kernel address): its third word, 1 H.264, 2 H.265,
 * anything else 0.
 */
static int dout_param_codec(unsigned long addr)
{
	unsigned int c;

	if (!addr)
		return 0;
	c = ((const unsigned int *)addr)[2];
	return c == 1 || c == 2 ? (int)c : 0;
}

void vpd_dout_parse(const struct video_property_t *p, int n, struct vpd_dout_info *in)
{
	unsigned int au_off = 0, ts_h = 0, ts_l = 0;
	unsigned long param = 0;
	int k, got_h = 0, got_l = 0, got_param = 0;

	memset(in, 0, sizeof(*in));
	in->slice_type = -1;
	in->identifier = -1;
	for (k = 0; k < n && p[k].id; k++) {
		unsigned int v = p[k].value, id = p[k].id;

		switch (id) {
		case 0x700: in->bs_len = v; break;
		case 0x701: in->bs_offset = v; break;
		case 0x704: in->ref_frame = v; break;
		case 0x705: in->identifier = v; break;
		case 0x809: in->slice_type = v; break;
		case 0x80b: in->checksum = v; break;
		case 0x820: in->slice_offset[0] = v; break;
		case 0x80d: case 0x80e: case 0x80f: in->slice_offset[id - 0x80c] = v; break;
		case 0x812: case 0x813: case 0x814: case 0x815: case 0x816:
			in->sps_to_svc[id - 0x812] = v;
			break;
		case 0x830: case 0x831: case 0x832: case 0x833: case 0x834:
			in->mb[id - 0x830] = v;
			break;
		case 0x840: case 0x841: case 0x842: case 0x843:
		case 0x844: case 0x845: case 0x846: case 0x847:
			in->cu[id - 0x840] = v;
			break;
		case 0x850: case 0x851: case 0x852: case 0x853: case 0x854:
			in->psnr_qp_evbr[id - 0x850] = v;
			break;
		case 0x855: in->motion_ratio = v; break;
		case 0x408: in->md_offset = v; break;
		case 0x409: ts_h = v; got_h = 1; break;
		case 0x40a: ts_l = v; got_l = 1; break;
		case 0x800: in->codec = (v & 0xf) ? 2 : 1; break;
		/*
		 * h26x_param_addr: the low 32 bits; in AArch64 the high ones
		 * in 0x811 (as em builds it and the vendor's aarch64 vpd reads
		 * it). The codec is read once the address is complete.
		 */
		case 0x810:
			param |= v;
			got_param |= 1;
			if (got_param == (NVT_ABI_64 ? 3 : 1))
				in->codec = dout_param_codec(param);
			break;
#if NVT_ABI_64
		case 0x811:
			param |= (unsigned long)v << 32;
			got_param |= 2;
			if (got_param == 3)
				in->codec = dout_param_codec(param);
			break;
#endif
		/* audio: the identifier (channel) comes first */
		case 0xc05: au_off = v; break;
		case 0xc06:
			if (in->identifier >= 0 && (int)p[k].pch == in->identifier) {
				in->bs_offset = au_off * in->identifier;
				in->bs_len = v;
			}
			break;
		case 0xc07:
			if (in->identifier >= 0 && (int)p[k].pch == in->identifier)
				in->au_bs_offset = v;
			break;
		case 0xc08:
			if (in->identifier >= 0 && (int)p[k].pch == in->identifier)
				in->au_bs_len = v;
			break;
		/* settings watched for new_bs */
		case 0x008: in->frame_rate = v; in->seen |= VPD_DOUT_SEEN_RATE; break;
		case 0x401: in->fps_ratio = v; in->seen |= VPD_DOUT_SEEN_RATIO; break;
		case 0x803: in->gop = v; in->seen |= VPD_DOUT_SEEN_GOP; break;
		case 0x003: in->dim = v; in->seen |= VPD_DOUT_SEEN_DIM; break;
		case 0x907: in->bitrate = v; in->seen |= VPD_DOUT_SEEN_BITRATE; break;
		}
	}
	if (got_h || got_l) {
		in->timestamp = ((unsigned long long)ts_h << 32) | ts_l;
		in->has_timestamp = 1;
	}
}

unsigned int vpd_dout_changes(const struct vpd_dout_info *in, struct vpd_dout_last *l)
{
	unsigned int f = 0;

#define WATCH(bit, field, flag) do { \
	if (in->seen & (bit)) { \
		if (in->field != l->field) \
			f |= (flag); \
		l->field = in->field; \
	} \
} while (0)
	WATCH(VPD_DOUT_SEEN_RATE, frame_rate, VPD_FLAG_NEW_FRAME_RATE);
	WATCH(VPD_DOUT_SEEN_RATIO, fps_ratio, VPD_FLAG_NEW_FRAME_RATE);
	WATCH(VPD_DOUT_SEEN_GOP, gop, VPD_FLAG_NEW_GOP);
	WATCH(VPD_DOUT_SEEN_DIM, dim, VPD_FLAG_NEW_DIM);
	WATCH(VPD_DOUT_SEEN_BITRATE, bitrate, VPD_FLAG_NEW_BITRATE);
#undef WATCH
	return f;
}

/* [ofs, ofs + len) inside a buffer of size bytes (no wrap of the sum) */
static int inside(unsigned int ofs, unsigned int len, unsigned int size)
{
	return ofs <= size && len <= size - ofs;
}

int vpd_dout_fill(const struct vpd_dout_info *in, const struct vpd_dout_mem *m,
		  unsigned long long ts, unsigned int new_bs, vpd_dout_bs_t *o)
{
	unsigned int len1, len2 = 0;
	int ok;

	memset(o, 0, sizeof(*o));
	/*
	 * What does not fit in buf[0] after the offset continues at buf[1].
	 * (The vendor splits by the buffer size alone, which reads offset
	 * bytes past buf[0] and leaves out as many at the wrap.)
	 */
	if (in->bs_offset < m->size && in->bs_len > m->size - in->bs_offset) {
		len1 = m->size - in->bs_offset;
		len2 = in->bs_len - len1;
	} else {
		len1 = in->bs_len;
	}
	o->ddr_id = m->ddr_id;
	if (in->slice_type == 5) {		/* audio: the channel's bitstream(s) */
		o->extra_va = m->va + in->bs_offset;
		o->extra_len = in->bs_len;
		if (in->au_bs_len) {
			o->bs_va = m->va + in->au_bs_offset;
			o->bs_pa = m->pa + in->au_bs_offset;
			o->bs_len = in->au_bs_len;
		} else {
			o->bs_va = m->va + in->bs_offset;
			o->bs_pa = m->pa + in->bs_offset;
			o->bs_len = in->bs_len;
		}
	} else {
		o->bs_va = m->va + in->bs_offset;
		o->bs_pa = m->pa + in->bs_offset;
		o->bs_len = len1;
		if (len2) {
			o->bs2_va = m->va2;
			o->bs2_pa = m->pa2;
			o->bs2_len = len2;
		}
	}
	if (in->slice_type == 5)
		ok = inside(in->bs_offset, in->bs_len, m->size) &&
		     (!in->au_bs_len || inside(in->au_bs_offset, in->au_bs_len, m->size));
	else
		ok = inside(in->bs_offset, len1, m->size) &&
		     (!len2 || (m->pa2 && inside(0, len2, m->size2)));
	o->new_bs = new_bs & (VPD_FLAG_NEW_FRAME_RATE | VPD_FLAG_NEW_GOP | VPD_FLAG_NEW_DIM |
			      VPD_FLAG_NEW_BITRATE);
	o->codec = in->codec;
	o->bitstream_type = in->slice_type < 0 ? 0 : (in->slice_type & 0xff);
	o->ref_frame = in->ref_frame & 0xff;
	o->checksum = in->checksum;
	o->timestamp = ts;
	memcpy(o->slice_offset, in->slice_offset, sizeof(o->slice_offset));
	o->sps_offset = in->sps_to_svc[0];
	o->pps_offset = in->sps_to_svc[1];
	o->vps_offset = in->sps_to_svc[2];
	o->bs_offset = in->sps_to_svc[3];
	o->svc_layer_type = in->sps_to_svc[4];
	memcpy(&o->intra_16_mb_num, in->mb, sizeof(in->mb));
	memcpy(&o->intra_32_cu_num, in->cu, sizeof(in->cu));
	memcpy(&o->psnr_y_mse, in->psnr_qp_evbr, sizeof(in->psnr_qp_evbr));
	o->motion_ratio = in->motion_ratio;
	return ok ? 0 : -1;
}

/* ---- buffers pulled from an entity ---- */

static unsigned int pval(const struct video_properties_t *p, unsigned int id, int *found)
{
	unsigned int i;

	if (found)
		*found = 0;
	if (!p || !p->p)
		return 0;
	for (i = 0; i < p->max_p_num && p->p[i].id; i++)
		if (p->p[i].id == id) {
			if (found)
				*found = 1;
			return p->p[i].value;
		}
	return 0;
}

static void bs_info(const struct video_properties_t *p, usr_enc_info *e)
{
	unsigned int i;

	for (i = 0; p && p->p && i < p->max_p_num && p->p[i].id; i++) {
		unsigned int id = p->p[i].id, v = p->p[i].value;

		if (id == 0x809) e->slice_type = v;
		else if (id == 0x853) e->qp_value = v;
		else if (id == 0x854) e->evbr_state = v;
		else if (id == 0x704) e->ref_frame = v;
		else if (id == 0x812) e->sps_offset = v;
		else if (id == 0x813) e->pps_offset = v;
		else if (id == 0x814) e->vps_offset = v;
		else if (id == 0x815) e->bs_offset = v;
		else if (id == 0x816) e->svc_layer_type = v;
		else if (id >= 0x830 && id <= 0x834) e->mb[id - 0x830] = v;
		else if (id >= 0x840 && id <= 0x847) e->cu[id - 0x840] = v;
		else if (id >= 0x850 && id <= 0x852) e->psnr[id - 0x850] = v;
		else if (id == 0x855) e->motion_ratio = v;
	}
}

int vpd_vgbuf_take(unsigned int t, int post, const struct video_properties_t *in,
		   const struct video_properties_t *out, const struct video_buf_t *b0,
		   const struct video_buf_t *b1, struct vpd_vgbuf *b)
{
	unsigned int dim = 0, bg = 0, th, tl;
	int fh, fl;

	memset(b, 0, sizeof(*b));
	b->ddr[0] = b0->ddr_id;
	b->pa[0] = b0->addr_pa;
	b->size[0] = b0->size;
	b->btype[0] = b0->btype;
	b->hdr[0] = b0->buf_header_addr;
	b->mtype[0] = b0->mtype;
	if (b1) {
		b->ddr[1] = b1->ddr_id;
		b->pa[1] = b1->addr_pa;
		b->size[1] = b1->size;
		b->btype[1] = b1->btype;
		b->hdr[1] = b1->buf_header_addr;
		b->mtype[1] = b1->mtype;
	}
	if (!post) {
		if ((t & ~2u) == TYPE_H26X_ENC || (t >= TYPE_DISPLAY0 && t <= TYPE_DISPLAY3)) {
			dim = pval(in, ID_SRC_DIM, NULL);
		} else if ((t & ~2u) == TYPE_VPE) {
			dim = pval(in, ID_SRC_DIM, NULL);
			bg = pval(in, ID_SRC_BG_DIM, NULL);
			b->extra = pval(in, 0x40c, NULL);
		} else {
			return -2;
		}
		th = pval(in, ID_TIMESTAMP_H, &fh);
		tl = pval(in, ID_TIMESTAMP_L, &fl);
	} else if (t == TYPE_CAPTURE || (t & ~2u) == TYPE_VPE) {
		dim = pval(in, ID_DST_BG_DIM, NULL);
		th = pval(in, ID_TIMESTAMP_H, &fh);
		tl = pval(in, ID_TIMESTAMP_L, &fl);
	} else if (t == TYPE_DECODER) {
		unsigned int fmt = pval(out, ID_DST_FMT, NULL);

		dim = pval(out, ID_DST_DIM, NULL);
		bg = pval(out, ID_DST_BG_DIM, NULL);
		b->btype[0] = fmt & 0xff;
		b->btype[1] = (fmt >> 8) & 0xff;
		th = pval(in, ID_TIMESTAMP_H, &fh);
		tl = pval(in, ID_TIMESTAMP_L, &fl);
		b->extra = pval(in, 0x40c, NULL);
	} else if ((t & ~2u) == TYPE_H26X_ENC) {
		unsigned int len = pval(out, ID_BITSTREAM_SIZE, NULL);

		dim = pval(in, ID_SRC_DIM, NULL);
		if (b0->size < len) {
			b->size[0] = b0->size;
			b->size[1] = len - b0->size;
		} else {
			b->size[0] = len;
			b->size[1] = 0;
		}
		bs_info(out, &b->enc);
		th = pval(in, ID_TIMESTAMP_H, &fh);
		tl = pval(in, ID_TIMESTAMP_L, &fl);
	} else if (t == TYPE_AU_GRAB) {
		unsigned int len = pval(out, 0xc06, NULL);

		if (!len)
			return -1;
		b->size[0] = len;
		b->w = b->h = 1;
		th = pval(out, ID_TIMESTAMP_H, &fh);
		tl = pval(out, ID_TIMESTAMP_L, &fl);
		b->timestamp = ((unsigned long long)th << 32) | tl;
		b->has_timestamp = fh || fl;
		return 0;
	} else {
		return -2;
	}
	if (!dim)
		return -1;
	b->w = dim >> 16;
	b->h = dim & 0xffff;
	b->bg_w = bg >> 16;
	b->bg_h = bg & 0xffff;
	b->timestamp = ((unsigned long long)th << 32) | tl;
	b->has_timestamp = fh || fl;
	return 0;
}

void vpd_vgbuf_fill(const struct vpd_vgbuf *b, vpd_vg_buffer_t *o)
{
	usr_buffer_info_t bi;
	usr_video_frame_info_t fi;

	memset(&bi, 0, sizeof(bi));
	bi.ddr_id = b->ddr[0];
	bi.addr_pa = b->pa[0];
	bi.size = b->size[0];
	bi.reserved = b->ddr[1];	/* the second plane's DDR */
	bi.addr_pa2 = b->pa[1];
	bi.size2 = b->size[1];
	memcpy((char *)o + offsetof(vpd_vg_buffer_t, buffer_info), &bi, sizeof(bi));
	memset(&fi, 0, sizeof(fi));
	fi.type = vpd_buf_type(b->btype[0]);
	fi.dim.w = b->w;
	fi.dim.h = b->h;
	fi.reserved0[0] = b->bg_w;
	fi.reserved0[1] = b->bg_h;
	fi.timestamp = b->timestamp;
	fi.reserved1[0] = b->extra;
	memcpy((char *)o + offsetof(vpd_vg_buffer_t, frame_info), &fi, sizeof(fi));
	memcpy((char *)o + offsetof(vpd_vg_buffer_t, enc_info), &b->enc, sizeof(b->enc));
}

/* ---- the platform info's audio part ---- */

static void au_put32(unsigned char *p, unsigned int v)
{
	p[0] = v;
	p[1] = v >> 8;
	p[2] = v >> 16;
	p[3] = v >> 24;
}

/* the next line of text at *p into buf (cut to size), 0 at the end */
static int au_line(const char **p, char *buf, size_t size)
{
	const char *nl;
	size_t n;

	if (!**p)
		return 0;
	nl = strchr(*p, '\n');
	n = nl ? (size_t)(nl - *p) : strlen(*p);
	if (n >= size)
		n = size - 1;
	memcpy(buf, *p, n);
	buf[n] = 0;
	*p = nl ? nl + 1 : *p + strlen(*p);
	return 1;
}

/*
 * As the vendor's slvsys_parsing_AuRxInfoParam() and AuTxInfoParam() over
 * kflow_audioio's vg_info: every entry cleared and unused (id -1), then
 * the RX rows, then the LB (TX loopback) rows into the grab entries and
 * the TX rows into the render entries, in their order. An entry: id
 * [9:0], chip [13:10], dev [17:14]; the kdrv engine; for a grab entry the
 * looped-back TX engine; rate, bit width, channels (stereo 2, mono 1),
 * the channel number; a description (render entries; loopback grab
 * entries "TX(engine) Loopback").
 */
void vpd_au_info_build(unsigned char *au, const char *text)
{
	unsigned char *e;
	int i, ng = 0, nr = 0, pass;

	for (i = 0; i < VPD_AU_GRAB_NUM; i++) {
		e = au + VPD_AU_GRAB_OFF + VPD_AU_GRAB_SIZE * i;
		memset(e, 0, VPD_AU_GRAB_SIZE);
		au_put32(e, 0x3ff);
	}
	for (i = 0; i < VPD_AU_RENDER_NUM; i++) {
		e = au + VPD_AU_RENDER_OFF + VPD_AU_RENDER_SIZE * i;
		memset(e, 0, VPD_AU_RENDER_SIZE);
		au_put32(e, 0x3ff);
	}
	for (pass = 0; pass < 2; pass++) {
		const char *p = text;
		char line[200];

		while (au_line(&p, line, sizeof(line))) {
			char t0, t1, op[16], desc[32];
			unsigned int chip, dev, eng, rate, width, stereo, chnum, ratio, txeng = 0;
			int queue, n, lb;

			if (line[0] == '#')
				continue;
			desc[0] = 0;
			n = sscanf(line, " %c%c %u %u: 0x%x %u %u %u, %u %u %d %15s %31s", &t0, &t1,
				   &chip, &dev, &eng, &rate, &width, &stereo, &chnum, &ratio, &queue,
				   op, desc);
			if (n < 9)
				continue;
			lb = t0 == 'L' && t1 == 'B';
			if (pass == 0 && t0 == 'T' && t1 == 'X' && nr < VPD_AU_RENDER_NUM) {
				e = au + VPD_AU_RENDER_OFF + VPD_AU_RENDER_SIZE * nr;
				au_put32(e, (nr++ & 0x3ff) | (chip & 0xf) << 10 | (dev & 0xf) << 14);
				au_put32(e + 4, eng);
				au_put32(e + 8, rate);
				au_put32(e + 12, width);
				au_put32(e + 16, stereo ? 2 : 1);
				au_put32(e + 20, chnum);
				if (n == 13)
					strncpy((char *)e + 24, desc, 31);
				continue;
			}
			if (!(pass == 0 && t0 == 'R' && t1 == 'X') && !(pass == 1 && lb))
				continue;
			if (ng >= VPD_AU_GRAB_NUM)
				continue;
			e = au + VPD_AU_GRAB_OFF + VPD_AU_GRAB_SIZE * ng;
			au_put32(e, (ng++ & 0x3ff) | (chip & 0xf) << 10 | (dev & 0xf) << 14);
			au_put32(e + 4, eng);
			au_put32(e + 12, rate);
			au_put32(e + 16, width);
			au_put32(e + 20, stereo ? 2 : 1);
			au_put32(e + 24, chnum);
			if (lb) {
				if (n == 13)
					sscanf(desc, "tx(%x)", &txeng);
				au_put32(e + 8, txeng);
				snprintf((char *)e + 28, VPD_AU_GRAB_SIZE - 28, "TX(%#x) Loopback", txeng);
			}
		}
	}
}

/* ---- the vendor build: VPD_PUT_COPY_MULTI_DIN entries ---- */

#if NVT_ABI_64
int vpd_build = VPD_BUILD_V2136;
int vpd_compat_din_v2132;

/*
 * AArch64: native callers get the aarch64 build's ABI (v2.136); the name
 * picks what 32-bit callers get: v2.133 (also for "" and "v2.136") or
 * v2.132, as in the AArch32 build.
 */
int vpd_set_vendor_build(const char *name)
{
	if (!name || !*name || !strcmp(name, "v2.136") || !strcmp(name, "v2.133"))
		vpd_compat_din_v2132 = 0;
	else if (!strcmp(name, "v2.132"))
		vpd_compat_din_v2132 = 1;
	else
		return -1;
	vpd_build = VPD_BUILD_V2136;
	return 0;
}

const char *vpd_vendor_build_name(void)
{
	return vpd_compat_din_v2132 ? "v2.136, 32-bit callers v2.132" :
				      "v2.136, 32-bit callers v2.133";
}
#else
int vpd_build = VPD_BUILD_V2133;

int vpd_set_vendor_build(const char *name)
{
	if (!name || !*name || !strcmp(name, "v2.133"))
		vpd_build = VPD_BUILD_V2133;
	else if (!strcmp(name, "v2.132"))
		vpd_build = VPD_BUILD_V2132;
	else
		return -1;
	return 0;
}

const char *vpd_vendor_build_name(void)
{
	return vpd_build == VPD_BUILD_V2132 ? "v2.132" : "v2.133";
}
#endif

/* the user's datain entries have no second fragment (v2.132, v2.136) */
static int din_short(void)
{
	return vpd_build != VPD_BUILD_V2133;
}

#define V2133_BUF_SIZE	VPD32_BUF	/* the AArch32 usr_buffer_info_t, both widths */
#define V2132_BUF_SIZE	(V2133_BUF_SIZE - 4)
#define BUF_GAP_AT	16				/* the word v2.132 lacks */

void vpd_usr_from_v2132(void *dst, size_t dsize, const void *src, size_t ssize,
			const unsigned short *bufs, int n)
{
	unsigned char *d = dst;
	const unsigned char *s = src;
	size_t dp = 0, sp = 0, len;
	int i;

	memset(dst, 0, dsize);
	for (i = 0; i < n; i++) {
		len = bufs[i] - dp;
		if (dp + len + V2133_BUF_SIZE > dsize || sp + len + V2132_BUF_SIZE > ssize)
			return;
		memcpy(d + dp, s + sp, len);
		dp += len;
		sp += len;
		memcpy(d + dp, s + sp, BUF_GAP_AT);
		memcpy(d + dp + BUF_GAP_AT + 4, s + sp + BUF_GAP_AT, V2132_BUF_SIZE - BUF_GAP_AT);
		dp += V2133_BUF_SIZE;
		sp += V2132_BUF_SIZE;
	}
	len = dsize - dp < ssize - sp ? dsize - dp : ssize - sp;
	memcpy(d + dp, s + sp, len);
}

void vpd_usr_to_v2132(void *dst, size_t dsize, const void *src, size_t ssize,
		      const unsigned short *bufs, int n)
{
	unsigned char *d = dst;
	const unsigned char *s = src;
	size_t dp = 0, sp = 0, len;
	int i;

	memset(dst, 0, dsize);
	for (i = 0; i < n; i++) {
		len = bufs[i] - sp;
		if (sp + len + V2133_BUF_SIZE > ssize || dp + len + V2132_BUF_SIZE > dsize)
			return;
		memcpy(d + dp, s + sp, len);
		dp += len;
		sp += len;
		memcpy(d + dp, s + sp, BUF_GAP_AT);
		memcpy(d + dp + BUF_GAP_AT, s + sp + BUF_GAP_AT + 4, V2132_BUF_SIZE - BUF_GAP_AT);
		dp += V2132_BUF_SIZE;
		sp += V2133_BUF_SIZE;
	}
	len = dsize - dp < ssize - sp ? dsize - dp : ssize - sp;
	memcpy(d + dp, s + sp, len);
}

unsigned int vpd_din_entry_size(void)
{
	return din_short() ? sizeof(vpd_multi_din_v2132_t) : sizeof(vpd_multi_din_t);
}

void vpd_din_from_user(vpd_multi_din_t *m, const void *entry)
{
	vpd_put_copy_din_t *d = &m->din;

	if (din_short()) {
		const vpd_multi_din_v2132_t *u = entry;
		const vpd_din_buf_v2132_t *ub = &u->din.din_buf;

		memset(m, 0, sizeof(*m));
		/* the gmlib words open_vpd keeps (12; the v2.136 entry has 14) */
		memcpy(m->user_private, u->user_private, sizeof(m->user_private));
		d->channel_fd = u->din.channel_fd;
		d->bs_len = u->din.bs_len;
		d->bs_buf = u->din.bs_buf;
		d->time_align_by_user = u->din.time_align_by_user;
		d->timeout_ms = u->din.timeout_ms;
		d->din_buf.va = ub->va;
		d->din_buf.pa = ub->pa;
		d->din_buf.size = ub->size;
		d->din_buf.total = ub->size;
		d->din_buf.used_size = ub->used_size;
		d->din_buf.user_flag = ub->user_flag;
		d->din_buf.fail_job_count = ub->fail_job_count;
		d->din_buf.reserved = ub->reserved;
		d->din_buf.time_ofs = ub->time_ofs;
		d->din_buf.timestamp = ub->timestamp;
		d->din_buf.ap_timestamp = ub->ap_timestamp;
		d->din_buf.priv = ub->priv;
		memcpy(d->reserved, u->din.reserved, sizeof(d->reserved));
	} else {
		memcpy(m, entry, sizeof(*m));
	}
	/* what both vendor builds take from the tail before using the entry */
	d->din_buf.ap_timestamp = (unsigned long long)d->reserved[1] << 32 | d->reserved[0];
	d->din_buf.user_flag = d->reserved[2];
	d->din_buf.reserved = d->reserved[4];
}

void vpd_din_out_offsets(unsigned int *fail_job_count, unsigned int *time_ofs)
{
	if (din_short()) {
		*fail_job_count = offsetof(vpd_multi_din_v2132_t, din.din_buf.fail_job_count);
		*time_ofs = offsetof(vpd_multi_din_v2132_t, din.din_buf.time_ofs);
	} else {
		*fail_job_count = offsetof(vpd_multi_din_t, din.din_buf.fail_job_count);
		*time_ofs = offsetof(vpd_multi_din_t, din.din_buf.time_ofs);
	}
}

/* ---- v2.132 encoder structures (AArch32 images, vpd_lib.h) ---- */

static unsigned int img32(const void *p, unsigned int ofs)
{
	unsigned int v;

	memcpy(&v, (const unsigned char *)p + ofs, 4);
	return v;
}

void vpd_enc_from_v2132(void *t32, const void *src)
{
	static const unsigned short bufs[] = { VPD32_ENC_BUFS };
	unsigned char *d = t32;

	/* everything after enc_type lands one word early: no force_keyframe */
	vpd_usr_from_v2132(d, VPD32_ENC, src, VPD_V2132_ENC_SIZE, bufs, 3);
	memmove(d + VPD32_ENC_KEYFRAME + 4, d + VPD32_ENC_KEYFRAME, VPD32_ENC - VPD32_ENC_KEYFRAME - 4);
	memset(d + VPD32_ENC_KEYFRAME, 0, 4);
}

/*
 * k: 42 words. The AArch32 vpd_dout_bs_t: extra_va 0, extra_len 4, ddr_id
 * 8, bs_va 12, bs_pa 16, bs_len 20, bs2_va 24, bs2_pa 28, bs2_len 32,
 * new_bs 36, codec 40, bitstream_type 44, ref_frame 48, reserved13 52,
 * checksum 56, reserved15 60, then timestamp (64) .. reserved (188) as in
 * v2.132 from its word 10.
 */
void vpd_bs_to_v2132(unsigned int *k, const void *bs32)
{
	static const unsigned char from[10] = { 0, 4, 12, 20, 36, 40, 44, 48, 52, 56 };
	int i;

	memset(k, 0, VPD_V2132_DOUT_SIZE - 64);
	for (i = 0; i < 10; i++)
		k[i] = img32(bs32, from[i]);
	k[3] += img32(bs32, 32);	/* one contiguous bitstream: bs_len + bs2_len */
	memcpy(&k[10], (const unsigned char *)bs32 + 64, 128);
}

/* the AArch32 vpd_get_copy_dout_t: channel_fd 0, bs 20, bs_buf_len 212, bs_buf 216,
 * extra_buf_len 220, extra_buf 224, retval 232, priv 236 */
void vpd_dout_from_v2132(void *d32, const void *src)
{
	unsigned char *d = d32;
	const unsigned char *s = src;

	memset(d, 0, VPD32_DOUT);
	memcpy(d, s, 20);
	memcpy(d + 212, s + 188, 4);
	memcpy(d + 216, s + 192, 4);
	memcpy(d + 220, s + 196, 4);
	memcpy(d + 224, s + 200, 4);
	memcpy(d + 236, s + 212, 4);
}

void vpd_dout_to_v2132(void *dst, const void *d32)
{
	unsigned char *o = dst;
	const unsigned char *d = d32;
	unsigned int k[42];

	memset(o, 0, VPD_V2132_DOUT_SIZE);
	memcpy(o, d, 20);
	vpd_bs_to_v2132(k, d + 20);
	memcpy(o + 20, k, sizeof(k));
	memcpy(o + 188, d + 212, 4);
	memcpy(o + 192, d + 216, 4);
	memcpy(o + 196, d + 220, 4);
	memcpy(o + 200, d + 224, 4);
	memcpy(o + 208, d + 232, 4);
	memcpy(o + 212, d + 236, 4);
}

/* ---- clear window ---- */

/* in 64 bits: a size that does not fit 32 is ~0u (bigger than any picture taken) */
unsigned int vpd_clrwin_size(unsigned int fmt, unsigned int w, unsigned int h)
{
	unsigned long long n = (unsigned long long)w * h;

	if (fmt == VPD_CLRWIN_YUV420)
		n = n * 3 / 2;
	else if (fmt == VPD_CLRWIN_YUV422)
		n *= 2;
	else
		return 0;
	return n > 0xffffffffull ? 0xffffffffu : (unsigned int)n;
}

/*
 * The Y, Cb and Cr of pixel (x, y) of a picture. A 4:2:0 picture's chroma
 * pairs are Cr Cb (NV21: HDAL's YUV420 on NA51103, which the display and
 * the vendor's scaler jobs read so); a 4:2:2 one is U Y V Y.
 */
static void clrwin_get(const unsigned char *p, unsigned int fmt, unsigned int w, unsigned int h,
		       unsigned int x, unsigned int y, unsigned char *yuv)
{
	if (fmt == VPD_CLRWIN_YUV420) {
		const unsigned char *c = p + w * h + (y / 2) * w + (x & ~1u);

		yuv[0] = p[y * w + x];
		yuv[1] = c[1];
		yuv[2] = c[0];
	} else {
		const unsigned char *q = p + y * w * 2 + (x & ~1u) * 2;

		yuv[0] = q[1 + (x & 1) * 2];
		yuv[1] = q[0];
		yuv[2] = q[2];
	}
}

static void clrwin_put(unsigned char *p, unsigned int fmt, unsigned int w, unsigned int h,
		       unsigned int x, unsigned int y, const unsigned char *yuv)
{
	if (fmt == VPD_CLRWIN_YUV420) {
		unsigned char *c = p + w * h + (y / 2) * w + (x & ~1u);

		p[y * w + x] = yuv[0];
		c[0] = yuv[2];
		c[1] = yuv[1];
	} else {
		unsigned char *q = p + y * w * 2 + (x & ~1u) * 2;

		q[1 + (x & 1) * 2] = yuv[0];
		q[0] = yuv[1];
		q[2] = yuv[2];
	}
}

/*
 * A rectangle painted into one frame, copied row by row into another frame
 * of the same format and size: the rectangle as vpd_clrwin_paint() takes it
 * (made even, the part out of the frame left), widened to whole pixel pairs
 * as the painter writes them.
 */
int vpd_clrwin_copy(unsigned char *dst, const unsigned char *src, unsigned int fmt, unsigned int fw,
		    unsigned int fh, int x, int y, int w, int h)
{
	unsigned int x0, x1, y0, y1, n, j;

	if (!vpd_clrwin_size(fmt, 2, 2))
		return -1;
	x &= ~1;
	y &= ~1;
	w &= ~1;
	h &= ~1;
	if (w <= 0 || h <= 0 || x >= (int)fw || y >= (int)fh || x + w <= 0 || y + h <= 0)
		return 0;
	x0 = x < 0 ? 0 : x;
	y0 = y < 0 ? 0 : y;
	x1 = x + w > (int)fw ? fw : (unsigned int)(x + w);
	y1 = y + h > (int)fh ? fh : (unsigned int)(y + h);
	n = (x1 - x0 + 1) & ~1u;
	if (x0 + n > fw)
		n = fw - x0;
	if (fmt == VPD_CLRWIN_YUV422) {
		for (j = y0; j < y1; j++)
			memcpy(dst + (j * fw + x0) * 2, src + (j * fw + x0) * 2, n * 2);
		return 0;
	}
	for (j = y0; j < y1; j++)
		memcpy(dst + j * fw + x0, src + j * fw + x0, n);
	for (j = y0 / 2; j <= (y1 - 1) / 2; j++)
		memcpy(dst + fw * fh + j * fw + x0, src + fw * fh + j * fw + x0, n);
	return 0;
}

/*
 * A one-colour picture (the usual "no video" picture): its Y, Cb, Cr in
 * yuv and 1; 0 for any other picture or format.
 */
int vpd_clrwin_uniform(const unsigned char *pic, unsigned int fmt, unsigned int w, unsigned int h,
		       unsigned char *yuv)
{
	unsigned int i, n;

	if (!w || !h || !vpd_clrwin_size(fmt, w, h))
		return 0;
	if (fmt == VPD_CLRWIN_YUV420) {
		const unsigned char *c = pic + w * h;

		n = w * h;
		for (i = 1; i < n; i++)
			if (pic[i] != pic[0])
				return 0;
		for (i = 2; i + 1 < n / 2; i += 2)
			if (c[i] != c[0] || c[i + 1] != c[1])
				return 0;
		yuv[0] = pic[0];
		yuv[1] = c[1];		/* NV21: Cr Cb */
		yuv[2] = c[0];
		return 1;
	}
	n = w * h * 2;
	for (i = 4; i + 3 < n; i += 4)
		if (pic[i] != pic[0] || pic[i + 1] != pic[1] || pic[i + 2] != pic[2] || pic[i + 3] != pic[1])
			return 0;
	if (pic[3] != pic[1])
		return 0;
	yuv[0] = pic[1];
	yuv[1] = pic[0];
	yuv[2] = pic[2];
	return 1;
}

/*
 * The rectangle of a frame (as vpd_clrwin_copy() takes it) as blocks a DMA
 * engine can fill or copy: Y and the 4:2:0 chroma, or the one 4:2:2 plane;
 * for a one-colour picture yuv (else NULL) each block's 32-bit fill
 * pattern, the bytes as vpd_clrwin_paint() writes them. The number of
 * blocks (0 when nothing is left in the frame), -1 for a format it does
 * not know.
 */
int vpd_clrwin_blocks(unsigned int fmt, unsigned int fw, unsigned int fh, int x, int y, int w, int h,
		      const unsigned char *yuv, struct vpd_clrwin_block *b)
{
	unsigned int x0, x1, y0, y1, n;

	if (!vpd_clrwin_size(fmt, 2, 2))
		return -1;
	x &= ~1;
	y &= ~1;
	w &= ~1;
	h &= ~1;
	if (w <= 0 || h <= 0 || x >= (int)fw || y >= (int)fh || x + w <= 0 || y + h <= 0)
		return 0;
	x0 = x < 0 ? 0 : x;
	y0 = y < 0 ? 0 : y;
	x1 = x + w > (int)fw ? fw : (unsigned int)(x + w);
	y1 = y + h > (int)fh ? fh : (unsigned int)(y + h);
	n = (x1 - x0 + 1) & ~1u;
	if (x0 + n > fw)
		n = fw - x0;
	if (fmt == VPD_CLRWIN_YUV422) {
		b[0].off = (y0 * fw + x0) * 2;
		b[0].lineoffset = fw * 2;
		b[0].width = n * 2;
		b[0].height = y1 - y0;
		b[0].pattern = yuv ? yuv[1] | yuv[0] << 8 | yuv[2] << 16 | (unsigned int)yuv[0] << 24 : 0;
		return 1;
	}
	b[0].off = y0 * fw + x0;
	b[0].lineoffset = fw;
	b[0].width = n;
	b[0].height = y1 - y0;
	b[0].pattern = yuv ? yuv[0] * 0x01010101u : 0;
	b[1].off = fw * fh + (y0 / 2) * fw + x0;
	b[1].lineoffset = fw;
	b[1].width = n;
	b[1].height = (y1 - 1) / 2 - y0 / 2 + 1;
	b[1].pattern = yuv ? yuv[2] | yuv[1] << 8 | yuv[2] << 16 | (unsigned int)yuv[1] << 24 : 0;
	return 2;
}

int vpd_clrwin_paint(unsigned char *frame, unsigned int fmt, unsigned int fw, unsigned int fh,
		     const unsigned char *pic, unsigned int pfmt, unsigned int pw, unsigned int ph,
		     int x, int y, int w, int h)
{
	return vpd_clrwin_paint_rows(frame, fmt, fw, fh, pic, pfmt, pw, ph, x, y, w, h, 0, h);
}

int vpd_clrwin_paint_rows(unsigned char *frame, unsigned int fmt, unsigned int fw, unsigned int fh,
			  const unsigned char *pic, unsigned int pfmt, unsigned int pw, unsigned int ph,
			  int x, int y, int w, int h, int j0, int j1)
{
	int i, j;

	if (!vpd_clrwin_size(fmt, 2, 2) || !vpd_clrwin_size(pfmt, 2, 2))
		return -1;
	pw &= ~1u;
	ph &= ~1u;
	x &= ~1;
	y &= ~1;
	w &= ~1;
	h &= ~1;
	if (!pw || !ph || w <= 0 || h <= 0)
		return 0;
	if (j0 < 0)
		j0 = 0;
	if (j1 > h)
		j1 = h;
	for (j = j0; j < j1; j++) {
		unsigned int sy = (unsigned int)j * ph / h, sx = 0, acc = 0;

		if (y + j < 0 || y + j >= (int)fh)
			continue;
		/* sx = i * pw / w, stepped (i * pw = sx * w + acc) */
		for (i = 0; i < w; i++) {
			unsigned char yuv[3];

			if (x + i >= 0 && x + i < (int)fw) {
				clrwin_get(pic, pfmt, pw, ph, sx, sy, yuv);
				clrwin_put(frame, fmt, fw, fh, x + i, y + j, yuv);
			}
			for (acc += pw; acc >= (unsigned int)w; acc -= w)
				sx++;
		}
	}
	return 0;
}

/* ---- HDAL process record (XM) ---- */

void vpd_hdal_info_set(vpd_hdal_module_info_t *rec, const vpd_hdal_module_info_t *m)
{
	unsigned int *pids = &rec->arg[VPD_HDAL_INFO_PIDS];
	unsigned int *count = &rec->arg[VPD_HDAL_INFO_COUNT];
	unsigned int pid = m->arg[3];
	int i;

	if (m->cmd == VPD_HDAL_CMD_PID) {
		if (m->arg[0]) {
			pids[*count % 8] = pid;
			(*count)++;
			rec->arg[VPD_HDAL_INFO_REG] |= 1;
		} else {
			for (i = 0; i < 8; i++)
				if (pids[i] == pid && pid) {
					pids[i] = 0;
					if (*count)
						(*count)--;
					break;
				}
			if (!*count)
				rec->arg[VPD_HDAL_INFO_REG] &= ~1u;
		}
	} else if (m->cmd == VPD_HDAL_CMD_FLAG) {
		rec->arg[VPD_HDAL_INFO_FLAG] = m->arg[0] ? 1 : 0;
	}
}
