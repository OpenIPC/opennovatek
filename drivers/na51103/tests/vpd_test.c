// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_vpd: graph descriptions, em fd slots, entity data to
 * em parameters (capture checked against open_em's video_data_cap_t),
 * features to gs modes, pools, notifications, time, user triggers and the
 * VPD_PUT_COPY_MULTI_DIN entries of both vendor builds.
 */
#include "host.h"
#include "../vpd/vpd_lib.c"
#include "../vpd/vpd_abi.c"
#include "../vpd/vpd_compat_lib.c"

#define NUL VPLIB_NULL_VALUE

/* ---- a graph builder ---- */

static unsigned char gbuf[16384];
static unsigned int glen, last_entity_head;

static void g_start(unsigned int type)
{
	vpd_graph_t *g = (vpd_graph_t *)gbuf;

	memset(gbuf, 0, sizeof(gbuf));
	glen = sizeof(vpd_graph_t);
	last_entity_head = 0;
	g->type = type;
	g->len = glen;
}

static void put32(unsigned int offs, unsigned int v)
{
	memcpy(gbuf + offs, &v, 4);
}

/* appends an entity; returns its head offset (for links) */
static unsigned int g_entity(unsigned int type, unsigned int sn, void **data)
{
	vpd_graph_t *g = (vpd_graph_t *)gbuf;
	unsigned int head = glen;
	vpd_entity_t *e = (vpd_entity_t *)(gbuf + head + VPD_ENTITY_HEAD_LEN);

	put32(head, VPD_ENTITY_MAGIC_NUM);
	put32(head + 4, 0);
	e->type = type;
	e->sn = sn;
	e->group_id = NUL;
	e->pool[0].type = VPD_END_POOL;
	if (last_entity_head)
		put32(last_entity_head + 4, head);
	else
		g->entity_offs = head;
	last_entity_head = head;
	glen = head + VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t) + vpd_entity_data_size(type);
	if (data)
		*data = e + 1;
	g->entity_nr++;
	g->len = glen;
	return head;
}

static unsigned int last_line;

static void g_line(unsigned int idx, int n, const unsigned int *in, const unsigned int *out)
{
	vpd_graph_t *g = (vpd_graph_t *)gbuf;
	unsigned int head = glen;
	int i;

	put32(head, VPD_LINE_MAGIC_NUM);
	put32(head + 4, 0);
	put32(head + 8, idx);
	put32(head + 12, n);
	for (i = 0; i < n; i++) {
		put32(head + 16 + i * 8, in[i]);
		put32(head + 20 + i * 8, out[i]);
	}
	if (g->line_offs)
		put32(last_line + 4, head);
	else
		g->line_offs = head;
	last_line = head;
	glen = head + 16 + n * 8;
	g->line_nr++;
	g->len = glen;
}

static vpd_entity_t *ent(unsigned int head)
{
	return (vpd_entity_t *)(gbuf + head + VPD_ENTITY_HEAD_LEN);
}

/* capture -> vpe -> h26x -> dataout, one line of three links */
static unsigned int h_cap, h_vpe, h_enc, h_dout;

static void build_encode_graph(void)
{
	vpd_cap_entity_t *cap;
	vpd_vpe_1_entity_t *vpe;
	vpd_h26x_enc_entity_t *enc;
	vpd_dout_entity_t *dout;
	unsigned int in[3], out[3];

	g_start(GRAPH_ENCODE);
	h_cap = g_entity(VPD_CAP_ENTITY_TYPE, EM_FD(TYPE_CAPTURE, 0, 1, 2), (void **)&cap);
	h_vpe = g_entity(VPD_VPE_1_ENTITY_TYPE, EM_FD(TYPE_VPE, 0, 0, 3), (void **)&vpe);
	h_enc = g_entity(VPD_H26X_ENC_ENTITY_TYPE, EM_FD(TYPE_H26X_ENC, 0, 0, 4), (void **)&enc);
	h_dout = g_entity(VPD_DOUT_ENTITY_TYPE, EM_FD(TYPE_DATAOUT, 0, 0, 5), (void **)&dout);

	memset(cap, 0xfe, sizeof(*cap));
	cap->pch = 3;
	cap->cap_vch = 1;
	cap->buf_offset = 0x100;
	cap->buf_size = 0x200;
	cap->dst_fmt = VPD_BUFTYPE_YUV420_SP;
	cap->src_bg_dim.w = 1920;
	cap->src_bg_dim.h = 1080;
	cap->dst_bg_dim.w = 1280;
	cap->dst_bg_dim.h = 720;
	cap->dst_rect.x = 0;
	cap->dst_rect.y = 0;
	cap->dst_rect.w = 1280;
	cap->dst_rect.h = 720;
	cap->crop_rect.x = 8;
	cap->crop_rect.y = 4;
	cap->crop_rect.w = 1904;
	cap->crop_rect.h = 1072;
	cap->target_fps = 25;
	cap->method = 2;
	cap->dma_number = 1;
	cap->drc_mode = NUL;
	cap->auto_aspect_ratio = 0;
	cap->dummy_skip = 2;
	cap->flip_mode = VPD_FLIP_HORIZONTAL;
	cap->is_right_extend = 0;
	cap->ext_manual_h = 16;
	cap->ext_manual_v = 8;
	cap->md_offset = 0x40;
	ent(h_cap)->pool[0].enable = 1;
	ent(h_cap)->pool[0].type = VPD_ENC_CAP_OUT_POOL;
	ent(h_cap)->pool[0].width = 1280;
	ent(h_cap)->pool[0].height = 720;
	ent(h_cap)->pool[0].dst_fmt = VPD_BUFTYPE_YUV420_SP;

	memset(vpe, 0xfe, sizeof(*vpe));
	vpe->pch = 0;
	vpe->pch_count = 1;
	vpe->src_fmt = VPD_BUFTYPE_YUV420_SP;
	vpe->dst_fmt = VPD_BUFTYPE_YUV420_SP;
	vpe->src_bg_dim.w = 1280;
	vpe->src_bg_dim.h = 720;
	vpe->draw_sequence = 1;
	vpe->predict_enable = 0;
	vpe->di_mode = 1;
	vpe->dn_mode = 2;
	vpe->shrp_mode = 1;
	vpe->false_color = 0;
	vpe->flip_mode = 0;
	vpe->rotate_mode = 3;

	memset(enc, 0, sizeof(*enc));
	enc->pch = 7;
	enc->enc_type = 1;
	enc->src_fmt = VPD_BUFTYPE_YUV420_SP;
	enc->src_rect.w = 1280;
	enc->src_rect.h = 720;
	enc->rc_mode = 1;
	enc->bitrate = 2000000;
	enc->i_qp.init_val = 26;
	enc->i_qp.min_val = 10;
	enc->i_qp.max_val = 51;
	enc->slice_type = 4;		/* not a known one: forced to I (null) */
	enc->slice_number = NUL;

	dout->id = 9;
	dout->src_frame_rate = 30;
	dout->fps_ratio = (1 << 16) | 2;	/* 1:2 */

	in[0] = h_cap; out[0] = h_vpe;
	in[1] = h_vpe; out[1] = h_enc;
	in[2] = h_enc; out[2] = h_dout;
	g_line(5, 3, in, out);
}

static void test_graph(void)
{
	vpd_entity_t *e;
	struct vpd_line line;
	int n;

	build_encode_graph();
	CHECK_EQ(vpd_graph_check(gbuf, glen, 16), 4);
	CHECK_EQ(vpd_graph_check(gbuf, glen, 3), -5);

	e = vpd_graph_next_entity(gbuf, NULL);
	CHECK(e == ent(h_cap));
	e = vpd_graph_next_entity(gbuf, e);
	CHECK(e == ent(h_vpe));
	e = vpd_graph_next_entity(gbuf, vpd_graph_next_entity(gbuf, e));
	CHECK(e == ent(h_dout));
	CHECK(vpd_graph_next_entity(gbuf, e) == NULL);

	CHECK_EQ(vpd_graph_next_line(gbuf, &line, 1), 1);
	CHECK_EQ(line.line_idx, 5);
	CHECK_EQ(line.link_nr, 3);
	CHECK(line.in[0] == ent(h_cap) && line.out[0] == ent(h_vpe));
	CHECK(line.in[2] == ent(h_enc) && line.out[2] == ent(h_dout));
	CHECK_EQ(vpd_graph_next_line(gbuf, &line, 0), 0);

	/* wrong total length, truncated, bad magics, a link to nowhere, loops */
	CHECK_EQ(vpd_graph_check(gbuf, glen - 4, 16), -1);
	((vpd_graph_t *)gbuf)->len = glen - 8;
	CHECK(vpd_graph_check(gbuf, glen - 8, 16) < 0);
	((vpd_graph_t *)gbuf)->len = glen;
	put32(h_vpe, 0x12345678);
	CHECK_EQ(vpd_graph_check(gbuf, glen, 16), -2);
	put32(h_vpe, VPD_ENTITY_MAGIC_NUM);
	put32(last_line + 16, h_vpe + 4);
	CHECK_EQ(vpd_graph_check(gbuf, glen, 16), -4);
	put32(last_line + 16, h_cap);
	put32(last_line + 12, 17);
	CHECK_EQ(vpd_graph_check(gbuf, glen, 16), -3);
	put32(last_line + 12, 3);
	put32(h_enc + 4, h_cap);	/* entity chain going back */
	CHECK_EQ(vpd_graph_check(gbuf, glen, 16), -2);
	put32(h_enc + 4, h_dout);
	put32(last_line + 4, last_line);	/* line pointing at itself */
	CHECK_EQ(vpd_graph_check(gbuf, glen, 16), -3);
	put32(last_line + 4, 0);
	ent(h_dout)->type = 99;
	CHECK_EQ(vpd_graph_check(gbuf, glen, 16), -2);
	ent(h_dout)->type = VPD_DOUT_ENTITY_TYPE;
	n = vpd_graph_check(gbuf, glen, 16);
	CHECK_EQ(n, 4);

	/* an empty graph is valid (it releases the graph at apply) */
	g_start(GRAPH_DISPLAY);
	CHECK_EQ(vpd_graph_check(gbuf, glen, 16), 0);
	CHECK_EQ(vpd_graph_check(gbuf, 10, 16), -1);
}

static void test_fd_slots(void)
{
	CHECK_EQ(vpd_em_type(0x10), 0x10);
	CHECK_EQ(vpd_em_type(0x71), 0x71);
	CHECK_EQ(vpd_em_type(0x30), 0);
	CHECK_EQ(vpd_em_type(0x82), 0);

	CHECK_EQ(vpd_fd_slot(TYPE_CAPTURE, 0, 0, 0), 0);
	CHECK_EQ(vpd_fd_slot(TYPE_CAPTURE, 3, 31, 7), 1023);
	CHECK_EQ(vpd_fd_slot(TYPE_CAPTURE, 0, 32, 0), -1);
	CHECK_EQ(vpd_fd_slot(TYPE_CAPTURE, 4, 0, 0), -1);
	CHECK_EQ(vpd_fd_slot(TYPE_DECODER, 0, 0, 0), 1024);
	CHECK_EQ(vpd_fd_slot(TYPE_DECODER, 0, 1, 0), -1);
	CHECK_EQ(vpd_fd_slot(TYPE_VPE, 1, 1, 255), 2048 + 255 + (3 << 8));
	CHECK_EQ(vpd_fd_slot(TYPE_VPE, 0, 2, 0), -1);
	CHECK_EQ(vpd_fd_slot(TYPE_OSG, 0, 0, 255), 4351);
	CHECK_EQ(vpd_fd_slot(TYPE_DISPLAY1, 0, 0, 0), 5024 + 0x61);
	CHECK_EQ(vpd_fd_slot(TYPE_DATAIN, 0, 0, 383), 5136 + 383);
	CHECK_EQ(vpd_fd_slot(TYPE_DATAIN, 0, 0, 384), -1);
	CHECK_EQ(vpd_fd_slot(TYPE_DATAOUT, 0, 0, 511), 7183);
	CHECK_EQ(vpd_fd_slot(TYPE_DATAOUT, 1, 0, 0), -1);
	CHECK_EQ(vpd_fd_slot(TYPE_H26X_ENC, 0, 0, 127), 7311);
	CHECK_EQ(vpd_fd_slot(TYPE_JPEG_ENC, 3, 0, 127), 7696 + 127 + 384);
	CHECK_EQ(vpd_fd_slot(TYPE_AU_GRAB, 3, 4, 15), 8208 + 15 + 16 * 19);
	CHECK_EQ(vpd_fd_slot(TYPE_AU_RENDER, 3, 4, 3), 8528 + 3 + 4 * 19);
	CHECK(vpd_fd_slot(TYPE_AU_RENDER, 3, 4, 3) < VPD_FD_SLOTS);
	CHECK_EQ(vpd_fd_slot(TYPE_AU_RENDER, 0, 0, 4), -1);
	CHECK_EQ(vpd_fd_slot(TYPE_IVS, 0, 0, 0), -1);
	CHECK_EQ(vpd_fd_slot(TYPE_CAPTURE, 0, -1, 0), -1);
	CHECK_EQ(vpd_fd_slot(TYPE_CAPTURE, 0, 0, -1), -1);
}

static struct vpd_em_data d;

static void test_em_cap(void)
{
	struct video_data_cap_t *c = (struct video_data_cap_t *)d.w;

	build_encode_graph();
	CHECK_EQ(vpd_build_em_data(ent(h_cap), &d), 19);
	CHECK_EQ(d.pch, 3);
	CHECK_EQ(d.vch, 1);
	/* the words land where open_em's capture data struct expects them */
	CHECK_EQ(c->pool_dim, (1280u << 16) | 720);
	CHECK_EQ(c->pch, 3);
	CHECK_EQ(c->dst_fmt, 0x10);
	CHECK_EQ(c->dst_bg_dim, (1280u << 16) | 720);
	CHECK_EQ(c->dst_xy, 0);
	CHECK_EQ(c->dst_dim, (1280u << 16) | 720);
	CHECK_EQ(c->buf_offset, 0x100);
	CHECK_EQ(c->buf_size, 0x200);
	CHECK_EQ(c->src_xy, (8u << 16) | 4);
	CHECK_EQ(c->src_dim, (1904u << 16) | 1072);
	CHECK_EQ(c->src_bg_dim, (1920u << 16) | 1080);
	CHECK_EQ(c->target_frame_rate, 25);
	CHECK_EQ(c->fps_ratio, NUL);
	CHECK_EQ(c->cap_feature, 2 | (1 << 8));	/* method 2, one dma, drc unset */
	CHECK_EQ(c->ext_manual_h, 16);
	CHECK_EQ(c->ext_manual_v, 8);
	CHECK_EQ(c->flip_rotate, 0x20);
	CHECK_EQ(c->dummy_skip, 2);
	CHECK_EQ(c->md_offset, 0x40);
	CHECK_EQ(d.w[19], NUL);	/* rest untouched */
	CHECK_EQ(sizeof(struct video_data_cap_t), 19 * 4);

	/* right extend sets the palette and its marker bits */
	((vpd_cap_entity_t *)vpd_entity_data(ent(h_cap)))->is_right_extend = 1;
	((vpd_cap_entity_t *)vpd_entity_data(ent(h_cap)))->pallete_idx = 3;
	vpd_build_em_data(ent(h_cap), &d);
	CHECK_EQ(c->cap_feature, 2 | (1 << 8) | 0x0a100000 | (3u << 28));

	/* a format em does not take is refused */
	((vpd_cap_entity_t *)vpd_entity_data(ent(h_cap)))->dst_fmt = 0x16;
	CHECK_EQ(vpd_build_em_data(ent(h_cap), &d), -1);
	CHECK_EQ(d.err, 1);
}

static void test_em_others(void)
{
	vpd_vpe_1_entity_t *vpe;
	vpd_h26x_enc_entity_t *enc;

	build_encode_graph();
	vpe = vpd_entity_data(ent(h_vpe));
	enc = vpd_entity_data(ent(h_enc));

	CHECK_EQ(vpd_build_em_data(ent(h_vpe), &d), 37);
	CHECK_EQ(d.w[3], 0);			/* pch */
	CHECK_EQ(d.w[4], 0x10);
	CHECK_EQ(d.w[5], NUL);			/* no source rect, no crop */
	CHECK_EQ(d.w[31], NUL);
	CHECK_EQ(d.w[7], (1280u << 16) | 720);
	CHECK_EQ(d.w[14], 1);			/* draw sequence 1, no palette */
	CHECK_EQ(d.w[15], (1 << 8) | (1 << 4) | 2);	/* sharpen, di 1, dn 2 */
	CHECK_EQ(d.w[16], NUL);			/* spnr/tmnr/sharpness unset */
	CHECK_EQ(d.w[18], 3);			/* rotate 180 */
	vpe->crop_rect.x = 2;
	vpe->crop_rect.y = 4;
	vpe->crop_rect.w = 100;
	vpe->crop_rect.h = 50;
	vpe->crop_bg_dim.w = 640;
	vpe->crop_bg_dim.h = 480;
	vpe->predict_enable = 1;
	vpe->is_combined_job = 1;
	vpe->dup_src_region = 2;
	vpe->aspect_ratio_palette = 5;
	vpd_build_em_data(ent(h_vpe), &d);
	CHECK_EQ(d.w[31], (2u << 16) | 4);
	CHECK_EQ(d.w[32], (100u << 16) | 50);
	CHECK_EQ(d.w[33], (640u << 16) | 480);
	{	/* as open_em reads them */
		struct video_data_vpe_t *v = (struct video_data_vpe_t *)d.w;

		CHECK_EQ(v->pool_dim, 0);
		CHECK_EQ(v->max_pch_index, 1);
		CHECK_EQ(v->pch_param[0].crop_xy, (2u << 16) | 4);
		CHECK_EQ(v->pch_param[0].crop_bg_dim, (640u << 16) | 480);
		CHECK_EQ(v->pch_param[0].didn_mode, (1 << 8) | (1 << 4) | 2);
		CHECK_EQ(v->pch_param[0].flip_rotate, 3);
		CHECK_EQ(v->pch_param[1].pch, NUL);
	}
	CHECK_EQ(d.w[14], 1 | (1 << 8) | (5 << 12) | (1 << 20) | (1 << 25) | (2u << 28));
	vpe->pch = NUL;
	CHECK_EQ(vpd_build_em_data(ent(h_vpe), &d), -1);
	CHECK_EQ(d.err, 2);

	CHECK_EQ(vpd_build_em_data(ent(h_enc), &d), 24 + sizeof(h26x_param_set) / 4);
	CHECK_EQ(d.w[0], 7);
	CHECK_EQ(d.w[4], (1280u << 16) | 720);
	CHECK_EQ(d.w[5], 0);			/* h264: bit 0 clear */
	CHECK_EQ(d.w[9], 2);			/* VBR */
	CHECK_EQ(d.w[11], 26 | (10 << 8) | (51 << 16));
	CHECK_EQ(d.w[13], 2000000);
	CHECK_EQ(d.w[14], 0x10000000);
	CHECK_EQ(d.w[17], NUL);
	CHECK_EQ(d.w[24], 0);			/* parameter set cleared */
	CHECK_EQ(((struct video_data_h26x_enc_t *)d.w)->bitrate, 2000000);
	CHECK_EQ(((struct video_data_h26x_enc_t *)d.w)->i_qp_value, 26 | (10 << 8) | (51 << 16));
	CHECK_EQ(offsetof(struct video_data_h26x_enc_t, hdal_params), 24 * 4);
	enc->enc_type = 2;
	enc->slice_type = 2;
	enc->slice_number = 3;
	enc->enable_source_out = 1;
	vpd_build_em_data(ent(h_enc), &d);
	CHECK_EQ(d.w[5], 1 | (1 << 8) | (3 << 12));
	CHECK_EQ(d.w[17], 2);
	enc->rc_mode = 4;
	CHECK_EQ(vpd_build_em_data(ent(h_enc), &d), -1);
	enc->rc_mode = 0;
	/* a filled parameter set goes as is */
	memset(&enc->hdal_params, 0x11, sizeof(enc->hdal_params));
	vpd_build_em_data(ent(h_enc), &d);
	CHECK_EQ(d.w[24], 0x11111111);
	CHECK_EQ(d.w[24 + 116], 0x11111111);
	CHECK_EQ(d.w[5], NUL);			/* the rest is not built then */

	CHECK_EQ(vpd_build_em_data(ent(h_dout), &d), 5);
	CHECK_EQ(d.w[0], 9);
	CHECK_EQ(d.w[3], 15);			/* 30 fps * 1/2 */
	CHECK_EQ(((struct video_data_dataout_t *)d.w)->frame_rate, 15);
	CHECK_EQ(((struct video_data_dataout_t *)d.w)->identifier, 9);
	CHECK_EQ(d.w[1], NUL);
	CHECK_EQ(d.vch, 9);
}

static void test_em_audio_disp(void)
{
	vpd_au_grab_entity_t *ag;
	vpd_disp_entity_t *disp;
	vpd_dec_entity_t *dec;
	unsigned int h;

	g_start(GRAPH_AU_GRAB);
	h = g_entity(VPD_AU_GRAB_ENTITY_TYPE, EM_FD(TYPE_AU_GRAB, 0, 0, 0), (void **)&ag);
	ag->sample_rate = 8000;
	ag->sample_bits = 16;
	ag->tracks = 1;
	ag->ch_bmp = 0x3;
	ag->frame_samples = 320;
	ag->pch_count = 2;
	ag->pch_param[0].pch = 1;
	ag->pch_param[0].vch = 2;
	ag->pch_param[0].enc_type = 3;
	ag->pch_param[0].buf_size = 0x12345;
	ag->pch_param[1].pch = 4;
	ag->pch_param[1].enc_type = 9;
	CHECK_EQ(vpd_build_em_data(ent(h), &d), 20);
	CHECK_EQ(d.w[6], 4);			/* largest pch */
	CHECK_EQ(d.w[7], 320);
	CHECK_EQ(d.w[9], 3 | (2 << 16));
	CHECK_EQ(d.w[12], 0x12345);
	CHECK_EQ(d.w[13], 3 | (2 << 4) | (0xffffu << 16));
	CHECK_EQ(d.w[15], 0);			/* enc type 9 -> 0 */
	{
		struct video_data_aenc_t *a = (struct video_data_aenc_t *)d.w;

		CHECK_EQ(a->frame_samples, 320);
		CHECK_EQ(a->pch_param[0].buf_length, 0x12345);
		CHECK_EQ(a->pch_param[1].pch, 4);
		CHECK_EQ(a->pch_param[2].pch, NUL);	/* the list ends */
	}
	ag->pch_count = 66;
	CHECK_EQ(vpd_build_em_data(ent(h), &d), -1);

	g_start(GRAPH_DISPLAY);
	h = g_entity(VPD_DISP_ENTITY_TYPE, EM_FD(TYPE_DISPLAY0, 0, 0, 0), (void **)&disp);
	disp->lcd_vch = 1;
	disp->src_fmt = 0x20;
	disp->src_bg_dim.w = 1920;
	disp->src_bg_dim.h = 1080;
	CHECK_EQ(vpd_build_em_data(ent(h), &d), 8);
	CHECK_EQ(d.w[0], (1920u << 16) | 1080);
	CHECK_EQ(d.w[5], 0x20);
	disp->src_rect.x = 8;
	disp->src_rect.w = 1280;
	vpd_build_em_data(ent(h), &d);
	CHECK_EQ(((struct video_data_display0_t *)d.w)->src_dim, (1280u << 16) | 0);
	CHECK_EQ(((struct video_data_display0_t *)d.w)->src_xy, 8u << 16);
	disp->lcd_vch = 6;
	CHECK_EQ(vpd_build_em_data(ent(h), &d), -1);
	CHECK_EQ(d.err, 3);
	disp->lcd_vch = 0;
	ent(h)->sn = EM_FD(TYPE_VPE, 0, 0, 0);	/* not a display fd */
	CHECK_EQ(vpd_build_em_data(ent(h), &d), -1);

	g_start(GRAPH_DISPLAY);
	h = g_entity(VPD_DEC_ENTITY_TYPE, EM_FD(TYPE_DECODER, 0, 0, 0), (void **)&dec);
	dec->pch = 2;
	dec->dst_fmt = 0x10;
	dec->codec_type = 2;
	dec->dec_out_mode = 1;
	dec->xm_word12 = 3;
	CHECK_EQ(vpd_build_em_data(ent(h), &d), 12);
	CHECK_EQ(d.w[9], 147);
	CHECK_EQ(d.w[10], 1 | (3 << 8));
	dec->codec_type = 7;
	vpd_build_em_data(ent(h), &d);
	CHECK_EQ(d.w[9], 144);
}

static void test_features(void)
{
	struct vpd_gs_mode m[16];
	int n;

	n = vpd_feature_modes(VPD_FLAG_HIGH_PRIORITY | VPD_FLAG_NO_PUTJOB | VPD_FLAG_DIR_CB |
			      VPD_FLAG_JOB_SEQUENCE_LAST | VPD_FLAG_NEED_TWO_JOB |
			      VPD_FLAG_OUTBUF_MAX_CNT, m);
	CHECK_EQ(n, 5);
	CHECK_EQ(m[0].mode, MODE_JOB_FLOW_PRIORITY);
	CHECK_EQ(m[0].value1, PRIO_HIGH);
	CHECK_EQ(m[1].mode, MODE_ENODE_STATUS);
	CHECK_EQ(m[1].value1, ENODE_NO_PJ);
	CHECK_EQ(m[2].mode, MODE_ENODE_STATUS);
	CHECK_EQ(m[2].value1, ENODE_DIRECT_CB);
	CHECK_EQ(m[3].mode, MODE_JOB_SEQUENCE);
	CHECK_EQ(m[3].value1, 0);
	CHECK_EQ(m[4].mode, MODE_NEED_TWO_JOB);
	CHECK_EQ(vpd_feature_modes(0x7ffff, m), 14);
	CHECK_EQ(vpd_feature_modes(0, m), 0);

	/* the reference clock's fps: a display's or a dataout's src_frame_rate */
	{
		static unsigned char eb[sizeof(vpd_entity_t) + 64] __attribute__((aligned(8)));
		vpd_entity_t *e = (vpd_entity_t *)eb;

		memset(eb, 0, sizeof(eb));
		e->type = VPD_DISP_ENTITY_TYPE;
		((vpd_disp_entity_t *)vpd_entity_data(e))->src_frame_rate = 25;
		CHECK_EQ(vpd_reference_clock_fps(e), 25);
		CHECK_EQ(*(unsigned int *)((char *)vpd_entity_data(e) + 48), 25);
		memset(eb, 0, sizeof(eb));
		e->type = VPD_DOUT_ENTITY_TYPE;
		((vpd_dout_entity_t *)vpd_entity_data(e))->src_frame_rate = 30;
		CHECK_EQ(*(unsigned int *)((char *)vpd_entity_data(e) + 12), 30);
		CHECK_EQ(vpd_reference_clock_fps(e), 30);
		e->type = VPD_VPE_1_ENTITY_TYPE;
		CHECK_EQ(vpd_reference_clock_fps(e), 0);
	}

	CHECK(vpd_feature_on_link(VPD_CAP_ENTITY_TYPE, 0));
	CHECK(!vpd_feature_on_link(VPD_DISP_ENTITY_TYPE, 0));
	CHECK(!vpd_feature_on_link(VPD_VPE_N_ENTITY_TYPE, 0));
	CHECK(vpd_feature_on_link(VPD_DISP_ENTITY_TYPE, 1));
	CHECK(vpd_feature_on_link(VPD_DOUT_ENTITY_TYPE, 1));
	CHECK(!vpd_feature_on_link(VPD_H26X_ENC_ENTITY_TYPE, 1));

	build_encode_graph();
	CHECK_EQ(vpd_group_priority(ent(h_cap)), 1);
	CHECK_EQ((unsigned int)vpd_group_priority(ent(h_vpe)), ENTITY_LOWEST_PRIORITY);
	CHECK_EQ(vpd_group_priority(ent(h_enc)), 0);
}

static void test_pools(void)
{
	vpd_pool_size_info_t p;
	unsigned int t[8];
	int opt, flag, i;

	CHECK(!strcmp(vpd_pool_name(VPD_ENC_OUT_POOL), "enc_out"));
	CHECK(!strcmp(vpd_pool_name(VPD_END_POOL), "end"));
	CHECK(!strcmp(vpd_pool_name(101), "user"));
	CHECK(vpd_pool_is_variable(VPD_ENC_OUT_POOL));
	CHECK(vpd_pool_is_variable(VPD_DISP0_ENC_OUT_POOL + 5));
	CHECK(vpd_pool_is_variable(VPD_DISP_DEC_IN_POOL));
	CHECK(!vpd_pool_is_variable(VPD_ENC_CAP_OUT_POOL));
	CHECK(!vpd_pool_is_variable(VPD_COMMON_POOL));

	vpd_pool_option(VPD_DISP0_IN_POOL, 0, &opt, &flag);
	CHECK_EQ(opt, 2);
	CHECK_EQ(flag, 0x16);
	vpd_pool_option(VPD_DISP0_IN_POOL, 1, &opt, &flag);
	CHECK_EQ(flag, 0x14);
	vpd_pool_option(VPD_ENC_CAP_OUT_POOL, 1, &opt, &flag);
	CHECK_EQ(opt, 0);
	CHECK_EQ(flag, 0x20);
	vpd_pool_option(VPD_ENC_OUT_POOL, 0, &opt, &flag);
	CHECK_EQ(flag, 40);
	vpd_pool_option(VPD_DISP_DEC_OUT_POOL, 0, &opt, &flag);
	CHECK_EQ(flag, 8);
	vpd_pool_option(120, 0, &opt, &flag);
	CHECK_EQ(flag, 32);

	memset(&p, 0, sizeof(p));
	for (i = 0; i < VPD_SHARED_POOL_NUM; i++)
		p.shared_pool[i] = VPD_END_POOL;
	p.type = VPD_ENC_CAP_OUT_POOL;
	p.size = 0x100000;
	CHECK_EQ(vpd_pool_members(&p, t), 0);	/* add_to_ms 0 */
	p.add_to_ms = 1;
	CHECK_EQ(vpd_pool_members(&p, t), 1);
	p.shared_pool[0] = VPD_ENC_SCL_OUT_POOL;
	p.shared_pool[2] = VPD_COMMON_POOL;
	CHECK_EQ(vpd_pool_members(&p, t), 3);
	CHECK_EQ(t[0], VPD_ENC_CAP_OUT_POOL);
	CHECK_EQ(t[1], VPD_ENC_SCL_OUT_POOL);
	CHECK_EQ(t[2], VPD_COMMON_POOL);
	p.type = 100;			/* a user pool has no shared members */
	CHECK_EQ(vpd_pool_members(&p, t), 1);
	p.ddr_id = 8;
	CHECK_EQ(vpd_pool_members(&p, t), -1);
}

static void test_notify(void)
{
	CHECK_EQ(vpd_notify_info_type(VG_SIGNAL_LOSS), INFO_TYPE_SIGNAL_LOSS);
	CHECK_EQ(vpd_notify_info_type(VG_FRAMERATE_CHANGE), INFO_TYPE_FRAMERATE_CHANGE);
	CHECK_EQ(vpd_notify_info_type(VG_AUDIO_BUFFER_OVERRUN), INFO_TYPE_AU_BUF_OVERRUN);
	CHECK_EQ(vpd_notify_info_type(VG_FRAME_DROP), 0);
	CHECK_EQ(vpd_entity_type_of_em(TYPE_CAPTURE), VPD_CAP_ENTITY_TYPE);
	CHECK_EQ(vpd_entity_type_of_em(TYPE_DISPLAY2), VPD_DISP_ENTITY_TYPE);
	CHECK_EQ(vpd_entity_type_of_em(TYPE_AU_GRAB), VPD_AU_GRAB_ENTITY_TYPE);
	CHECK_EQ(vpd_entity_type_of_em(0x99), VPD_NONE_ENTITY_TYPE);
}

static void test_time(void)
{
	vplibTimeval_t last, cur;

	cur.tv_sec = 5;
	cur.tv_usec = 500000;
	CHECK_EQ(vplib_timeval_to_jiffies(&cur), 5500);

	/* unset: two frames after the current frame boundary */
	last.tv_sec = 0;
	last.tv_usec = 0;
	CHECK_EQ(vplib_get_din_timestamp(&last, &cur, 40000), 0);
	CHECK_EQ(last.tv_sec, 5);
	CHECK_EQ(last.tv_usec, 40000 * (500000 / 40000 + 2));

	/* 100 ms later on a 40 ms grid: two whole frames */
	last.tv_sec = 5;
	last.tv_usec = 0;
	cur.tv_sec = 5;
	cur.tv_usec = 100000;
	CHECK_EQ(vplib_get_din_timestamp(&last, &cur, 40000), 0);
	CHECK_EQ(last.tv_usec, 80000);
	/* not yet one frame: advances one */
	cur.tv_usec = 90000;
	vplib_get_din_timestamp(&last, &cur, 40000);
	CHECK_EQ(last.tv_usec, 120000);
	/* across a second */
	last.tv_sec = 5;
	last.tv_usec = 980000;
	cur.tv_sec = 6;
	cur.tv_usec = 60000;
	vplib_get_din_timestamp(&last, &cur, 40000);
	CHECK_EQ(last.tv_sec, 6);
	CHECK_EQ(last.tv_usec, 60000);
	/* a jump back of more than ten minutes */
	last.tv_sec = 1000;
	cur.tv_sec = 100;
	CHECK_EQ(vplib_get_din_timestamp(&last, &cur, 40000), -1);
	/* more than an hour ahead: restart */
	last.tv_sec = 100;
	last.tv_usec = 0;
	cur.tv_sec = 4000;
	cur.tv_usec = 0;
	vplib_get_din_timestamp(&last, &cur, 40000);
	CHECK_EQ(last.tv_sec, 4000);
	CHECK_EQ(last.tv_usec, 80000);
	CHECK_EQ(vplib_get_din_timestamp(&last, &cur, 0), -1);
}

static void test_usr(void)
{
	usr_proc_trigger_capture_t t;
	usr_param_cap_src_t src;
	usr_param_cap_dst_t dst;
	usr_param_cap_t cap;
	usr_proc_trigger_vpe_t v;
	usr_param_vpe_t p;
	usr_cap_cb_info ci;
	usr_proc_cap_cb_info_t co;
	usr_enc_cb_info ei;
	usr_proc_adv_enc_cb_info_t eo;
	usr_au_grab_cb_info gi;
	usr_proc_au_grab_cb_info_t go;

	memset(&t, 0, sizeof(t));
	t.src_bg_dim.w = 1920;
	t.src_bg_dim.h = 1080;
	t.dst_bg_dim.w = 704;
	t.dst_bg_dim.h = 576;
	t.out_frame_info.type = VPD_BUFTYPE_YUV420_SP;
	t.out_frame_info.dim.w = 704;
	t.out_frame_info.dim.h = 576;
	t.info.ch = 2;
	t.info.path = 1;
	t.info.frame_rate = 25;
	t.ext_manual_h = 800;		/* not below the bg width: dropped */
	t.ext_manual_v = 10;
	t.cap_method = 2;
	vpd_usr_capture_args(&t, &src, &dst, &cap);
	CHECK_EQ(src.rect.w, 1920);
	CHECK_EQ(src.rect.x, 0);
	CHECK_EQ(dst.rect.w, 704);
	CHECK_EQ(dst.type, 0x10);
	CHECK_EQ(dst.ext_manual_h, 0);
	CHECK_EQ(dst.ext_manual_v, 10);
	CHECK_EQ(dst.cap_method, 2);
	CHECK_EQ(cap.cap_ch, 2);
	CHECK_EQ(cap.frame_rate, 25);
	t.scale.enable = 1;
	t.scale.src_crop.x = 16;
	t.scale.dst_rect.w = 352;
	vpd_usr_capture_args(&t, &src, &dst, &cap);
	CHECK_EQ(src.rect.x, 16);
	CHECK_EQ(dst.rect.w, 352);

	memset(&v, 0, sizeof(v));
	v.scale.dst_rect.w = 640;
	v.transform.flip_mode = 1;	/* ignored: transform disabled */
	v.quality.enable = 1;
	v.quality.di_mode = 3;
	v.side_info_size = 77;
	vpd_usr_vpe_param(&v, &p);
	CHECK_EQ(p.dst_rect.w, 640);
	CHECK_EQ(p.flip_mode, 0);
	CHECK_EQ(p.di_mode, 3);
	CHECK_EQ(p.side_info_size, 77);

	memset(&ci, 0, sizeof(ci));
	ci.fd = 0x10000001;
	ci.status = 1;
	ci.timestamp = 0x123456789ULL;
	ci.out_addr_pa = 0x8000000;
	ci.out_w = 704;
	ci.out_fmt = 0x10;
	CHECK_EQ(vpd_usr_recv_fill(VPD_CB_CAP, &ci, 0xabc, &co), NVT_ABI(48, 56));
	CHECK_EQ(co.fd, 0x10000001);
	CHECK_EQ(co.timestamp, 0x123456789ULL);
	CHECK_EQ(co.addr_pa, 0x8000000);
	CHECK_EQ(co.out_w, 704);
	CHECK_EQ(co.p_user_data, 0xabc);

	memset(&ei, 0, sizeof(ei));
	ei.bs_addr_pa = 1;
	ei.bs_info = 2;
	ei.bs_len = 3;
	ei.bs_ddr_id = 4;
	ei.slice_type = 5;
	ei.sps_offset = 6;
	ei.psnr_v_mse = 7;
	ei.motion_ratio = 8;
	ei.timestamp = 9;
	vpd_usr_recv_fill(VPD_CB_ENC, &ei, 10, &eo);
	CHECK_EQ(eo.addr_pa, 1);
	CHECK_EQ(eo.bs_info, 2);
	CHECK_EQ(eo.bs_len, 3);
	CHECK_EQ(eo.ddr_id, 4);
	CHECK_EQ(eo.slice_type, 5);
	CHECK_EQ(eo.stats[0], 6);
	CHECK_EQ(eo.stats[20], 7);
	CHECK_EQ(eo.motion_ratio, 8);
	CHECK_EQ(eo.timestamp, 9);
	CHECK_EQ(eo.p_user_data, 10);

	memset(&gi, 0, sizeof(gi));
	gi.timestamp = 5;
	gi.ch[31].size = 99;
	CHECK_EQ(vpd_usr_recv_fill(VPD_CB_AU_GRAB, &gi, 1, &go), NVT_ABI(280, 288));
	CHECK_EQ(go.timestamp, 5);
	CHECK_EQ(go.ch[31].size, 99);
	CHECK_EQ(go.p_user_data, 1);

	CHECK_EQ(vpd_cb_info_size(VPD_CB_AU_GRAB), 268);
	CHECK_EQ(vpd_cb_info_size(VPD_CB_ENC), 136);
	CHECK_EQ(vpd_cb_info_size(8), -1);
	CHECK_EQ(vpd_usr_recv_fill(8, &gi, 0, &go), -1);
}

#define P(i, v) { .pch = 0, .id = (i), .value = (v) }
#define PC(c, i, v) { .pch = (c), .id = (i), .value = (v) }

static void test_dout(void)
{
	struct video_property_t video[] = {
		P(0x008, 25), P(0x003, (1920u << 16) | 1080), P(0x803, 50), P(0x907, 2000000),
		P(0x700, 0x3000), P(0x701, 0x100), P(0x809, 2), P(0x704, 1), P(0x80b, 0xabcd),
		P(0x820, 0), P(0x80d, 0x400), P(0x812, 0x10), P(0x816, 3), P(0x830, 11),
		P(0x847, 18), P(0x853, 30), P(0x855, 7), P(0x409, 1), P(0x40a, 2), P(0x800, 1),
		P(0, 0), P(0x700, 0x9999),	/* after the end: ignored */
	};
	struct video_property_t audio[] = {
		P(0x809, 5), P(0x705, 2), PC(1, 0xc05, 0x100), PC(1, 0xc06, 0x80),
		PC(2, 0xc05, 0x100), PC(2, 0xc06, 0x60), PC(2, 0xc07, 0x700), PC(2, 0xc08, 0x20),
	};
	struct vpd_dout_info in;
	struct vpd_dout_last last;
	struct vpd_dout_mem m;
	vpd_dout_bs_t o;

	vpd_dout_parse(video, sizeof(video) / sizeof(video[0]), &in);
	CHECK_EQ(in.bs_len, 0x3000);
	CHECK_EQ(in.bs_offset, 0x100);
	CHECK_EQ(in.slice_type, 2);
	CHECK_EQ(in.has_timestamp, 1);
	CHECK_EQ(in.timestamp, (1ULL << 32) | 2);
	CHECK_EQ(in.codec, 2);

	/*
	 * the codec from the encoder's parameter set, its address in 0x810
	 * (and, 64-bit, the high half in 0x811; a bound AArch64 encode's
	 * dataout job): only a complete address is read
	 */
	{
		static unsigned int params[4] = { 0, 0, 2, 0 };	/* third word: H.265 */
		unsigned long a = (unsigned long)params;
		struct vpd_dout_info pi;
		struct video_property_t pp[] = {
			P(0x800, 0), P(0x810, (unsigned int)a),	/* 0x800: H.264, then the set's */
#if NVT_ABI_64
			P(0x811, (unsigned int)(a >> 32)),
#endif
		};
		struct video_property_t lo_only[] = { P(0x800, 0), P(0x810, (unsigned int)a) };

		vpd_dout_parse(pp, sizeof(pp) / sizeof(pp[0]), &pi);
		CHECK_EQ(pi.codec, 2);
		params[2] = 7;
		vpd_dout_parse(pp, sizeof(pp) / sizeof(pp[0]), &pi);
		CHECK_EQ(pi.codec, 0);
		params[2] = 2;
		vpd_dout_parse(lo_only, 2, &pi);
		CHECK_EQ(pi.codec, NVT_ABI_64 ? 1 : 2);	/* 64-bit: half an address is not read */
	}

	memset(&last, 0, sizeof(last));
	CHECK_EQ(vpd_dout_changes(&in, &last), VPD_FLAG_NEW_FRAME_RATE | VPD_FLAG_NEW_GOP |
					     VPD_FLAG_NEW_DIM | VPD_FLAG_NEW_BITRATE);
	CHECK_EQ(vpd_dout_changes(&in, &last), 0);
	in.bitrate = 1000000;
	CHECK_EQ(vpd_dout_changes(&in, &last), VPD_FLAG_NEW_BITRATE);

	/* the bitstream fits in buf[0] */
	m.va = 0x1000000; m.pa = 0x8000000; m.size = 0x4000; m.va2 = 0; m.pa2 = 0; m.size2 = 0;
	m.ddr_id = 1;
	CHECK_EQ(vpd_dout_fill(&in, &m, 1234, 0x10, &o), 0);
	CHECK_EQ(o.bs_va, 0x1000100);
	CHECK_EQ(o.bs_pa, 0x8000100);
	CHECK_EQ(o.bs_len, 0x3000);
	CHECK_EQ(o.bs2_len, 0);
	CHECK_EQ(o.extra_len, 0);
	CHECK_EQ(o.ddr_id, 1);
	CHECK_EQ(o.bitstream_type, 2);
	CHECK_EQ(o.ref_frame, 1);
	CHECK_EQ(o.checksum, 0xabcd);
	CHECK_EQ(o.timestamp, 1234);
	CHECK_EQ(o.new_bs, 0x10);
	CHECK_EQ(o.slice_offset[1], 0x400);
	CHECK_EQ(o.sps_offset, 0x10);
	CHECK_EQ(o.svc_layer_type, 3);
	CHECK_EQ(o.intra_16_mb_num, 11);
	CHECK_EQ(o.merge_cu_num, 18);
	CHECK_EQ(o.qp_value, 30);
	CHECK_EQ(o.motion_ratio, 7);
	/* wrapped: what does not fit after the offset comes from buf[1] */
	m.size = 0x2000;
	m.va2 = 0x2000000;
	m.pa2 = 0x9000000;
	m.size2 = 0x2000;
	CHECK_EQ(vpd_dout_fill(&in, &m, 0, 0, &o), 0);
	CHECK_EQ(o.bs_va, 0x1000100);
	CHECK_EQ(o.bs_len, 0x1f00);
	CHECK_EQ(o.bs2_va, 0x2000000);
	CHECK_EQ(o.bs2_len, 0x1100);
	/* buf[1] too short for the rest: refused */
	m.size2 = 0x1000;
	CHECK_EQ(vpd_dout_fill(&in, &m, 0, 0, &o), -1);

	/*
	 * cb2: a 0x16895-byte picture in a buffer of 0x14000 (the half-size
	 * retry) with no second fragment, and gs saying 0x40000: copied past
	 * the pool's mapping. With the real size it is refused, not copied.
	 */
	in.bs_offset = 0;
	in.bs_len = 0x16895;
	m.size = 0x14000; m.va2 = m.pa2 = m.size2 = 0;
	CHECK_EQ(vpd_dout_fill(&in, &m, 0, 0, &o), -1);
	/* the same picture wrapped into a ring pool's buffer: two parts */
	m.va2 = 0x2000000; m.pa2 = 0x9000000; m.size2 = 0x14000;
	CHECK_EQ(vpd_dout_fill(&in, &m, 0, 0, &o), 0);
	CHECK_EQ(o.bs_len, 0x14000);
	CHECK_EQ(o.bs2_len, 0x2895);
	/* an offset past the buffer */
	in.bs_offset = 0x15000;
	in.bs_len = 0x10;
	CHECK_EQ(vpd_dout_fill(&in, &m, 0, 0, &o), -1);

	/* audio: the identifier's channel */
	vpd_dout_parse(audio, sizeof(audio) / sizeof(audio[0]), &in);
	CHECK_EQ(in.identifier, 2);
	CHECK_EQ(in.bs_len, 0x60);
	CHECK_EQ(in.bs_offset, 0x200);
	CHECK_EQ(in.au_bs_len, 0x20);
	CHECK_EQ(in.has_timestamp, 0);
	m.va = 0x1000000; m.pa = 0x8000000; m.size = 0x4000;
	CHECK_EQ(vpd_dout_fill(&in, &m, 0, 0, &o), 0);
	CHECK_EQ(o.bitstream_type, 5);
	CHECK_EQ(o.extra_va, 0x1000200);
	CHECK_EQ(o.extra_len, 0x60);
	CHECK_EQ(o.bs_va, 0x1000700);
	CHECK_EQ(o.bs_len, 0x20);
	/* an audio channel past the buffer: refused */
	m.size = 0x700;
	CHECK_EQ(vpd_dout_fill(&in, &m, 0, 0, &o), -1);
}

static void test_usr_codec(void)
{
	static usr_proc_trigger_adv_encode_t t;
	static usr_proc_trigger_decode_t dt;
	usr_video_adv_h26xenc_param_t hp;
	usr_video_jpeg_encode_param_t jp;
	usr_video_frame_info_t fi;

	memset(&t, 0, sizeof(t));
	t.enc_type = 1;
	t.force_keyframe = 1;
	t.in_frame_info.dim.w = 1920;
	t.h26x.update_mask = H26X_UPD_FEATURE | H26X_UPD_RATE_CONTROL | H26X_UPD_MOTION_AQ |
			     H26X_UPD_MASK_WIN;
	t.h26x.param_ver = 9;
	vpd_usr_h26x_param(&t, &hp);
	CHECK_EQ(hp.enc_type, 1);
	CHECK_EQ(hp.force_keyframe, 1);
	CHECK_EQ((int)hp.slice_type, -1);
	CHECK_EQ(hp.in_frame_info.dim.w, 1920);
	CHECK((char *)hp.params.p_enc_feature == (char *)&t + NVT_ABI(300, 372));
	CHECK((char *)hp.params.p_rate_control == (char *)&t + NVT_ABI(368, 440));
	CHECK((char *)hp.params.p_motion_aq == (char *)&t + NVT_ABI(732, 816));
	CHECK(hp.params.p_vui == NULL);
	CHECK(hp.params.p_mask_win == NULL);
	CHECK_EQ(hp.param_ver, 9);

	t.enc_type = 0;
	t.jpeg_fps_ratio = (1 << 16) | 25;
	t.jpeg.param.image_quality = 70;
	t.jpeg.param.src_dim.w = 640;
	vpd_usr_jpeg_param(&t, &jp);
	CHECK_EQ(jp.enc_type, VPUSR_ENC_TYPE_JPEG);
	CHECK_EQ(jp.fps_ratio.numerator, 25);
	CHECK_EQ(jp.fps_ratio.denominator, 1);
	CHECK_EQ(jp.jpeg.image_quality, 70);
	CHECK_EQ(jp.jpeg.src_dim.w, 640);

	memset(&dt, 0, sizeof(dt));
	dt.decoded_out_frame_info.type = 0x10;
	dt.decoded_out_frame_info.src_fmt = 2;
	dt.decoded_out_frame_info.max_ref_num = 3;
	vpd_usr_decode_info(&dt, &fi);
	CHECK_EQ(fi.type, 0x10);
	CHECK_EQ(fi.src_fmt, 147);
	CHECK_EQ(fi.max_ref_num, 3);
	dt.decoded_out_frame_info.src_fmt = 9;
	vpd_usr_decode_info(&dt, &fi);
	CHECK_EQ(fi.src_fmt, 144);
}

static void test_vgbuf(void)
{
	struct video_property_t inp[] = {
		P(ID_DST_BG_DIM, (640u << 16) | 480), P(ID_TIMESTAMP_H, 0), P(ID_TIMESTAMP_L, 99),
		P(0, 0),
	};
	struct video_property_t outp[] = {
		P(ID_BITSTREAM_SIZE, 0x1800), P(0x809, 2), P(0x853, 28), P(0x841, 5), P(0, 0),
	};
	struct video_properties_t in = { 4, inp }, out = { 5, outp };
	struct video_buf_t b0, b1;
	struct vpd_vgbuf b;
	static vpd_vg_buffer_t o;

	memset(&b0, 0, sizeof(b0));
	memset(&b1, 0, sizeof(b1));
	b0.mtype = TYPE_FIX_MEM;
	b0.btype = 0x10;
	b0.addr_pa = 0x7000000;
	b0.ddr_id = 1;
	b0.size = 0x1000;
	b1.addr_pa = 0x7100000;
	CHECK_EQ(vpd_vgbuf_take(TYPE_CAPTURE, 1, &in, &out, &b0, &b1, &b), 0);
	CHECK_EQ(b.w, 640);
	CHECK_EQ(b.h, 480);
	CHECK_EQ(b.timestamp, 99);
	CHECK_EQ(b.has_timestamp, 1);
	vpd_vgbuf_fill(&b, &o);
	CHECK_EQ(o.buffer_info.addr_pa, 0x7000000);
	CHECK_EQ(o.buffer_info.ddr_id, 1);
	CHECK_EQ(o.buffer_info.size, 0x1000);
	CHECK_EQ(o.frame_info.type, 0x10);
	CHECK_EQ(o.frame_info.dim.w, 640);
	CHECK_EQ(o.frame_info.timestamp, 99);

	/* an encoder's output: the bitstream wraps into buf1 */
	CHECK_EQ(vpd_vgbuf_take(TYPE_H26X_ENC, 1, &in, &out, &b0, &b1, &b), -1);	/* no src_dim */
	inp[0].id = ID_SRC_DIM;
	CHECK_EQ(vpd_vgbuf_take(TYPE_H26X_ENC, 1, &in, &out, &b0, &b1, &b), 0);
	CHECK_EQ(b.size[0], 0x1000);
	CHECK_EQ(b.size[1], 0x800);
	CHECK_EQ(b.enc.slice_type, 2);
	CHECK_EQ(b.enc.qp_value, 28);
	CHECK_EQ(b.enc.cu[1], 5);
	/* the input of a display */
	CHECK_EQ(vpd_vgbuf_take(TYPE_DISPLAY0, 0, &in, &out, &b0, &b1, &b), 0);
	CHECK_EQ(b.w, 640);
	CHECK_EQ(vpd_vgbuf_take(TYPE_CAPTURE, 0, &in, &out, &b0, &b1, &b), -2);
	CHECK_EQ(vpd_vgbuf_take(TYPE_OSG, 1, &in, &out, &b0, &b1, &b), -2);
}

static void test_em_sizes(void)
{
	/* em copies its own size out of the words */
	CHECK(sizeof(struct video_data_aenc_t) <= VPD_EM_DATA_WORDS * 4);
	CHECK(sizeof(struct video_data_h26x_enc_t) <= VPD_EM_DATA_WORDS * 4);
	CHECK(sizeof(struct video_data_vpe_t) <= VPD_EM_DATA_WORDS * 4);
	CHECK_EQ(sizeof(struct video_data_jpeg_e_t), 15 * 4);
	CHECK_EQ(sizeof(struct video_data_datain_t), 7 * 4);
	CHECK_EQ(sizeof(struct video_data_decode_t), 12 * 4);
	CHECK_EQ(sizeof(struct video_data_adec_t), 9 * 4);
	CHECK_EQ(sizeof(struct video_data_di_t), 11 * 4);
}

static unsigned int le32(const unsigned char *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (unsigned int)p[3] << 24;
}

/* a DMA engine's block fill / copy, as open_vpd hands the blocks to HWCOPY */
static void blk_fill(unsigned char *f, const struct vpd_clrwin_block *b)
{
	unsigned int j, i;

	for (j = 0; j < b->height; j++)
		for (i = 0; i < b->width; i++)
			f[b->off + j * b->lineoffset + i] = (unsigned char)(b->pattern >> (8 * (i & 3)));
}

static void blk_copy(unsigned char *d, const unsigned char *s, const struct vpd_clrwin_block *b)
{
	unsigned int j;

	for (j = 0; j < b->height; j++)
		memcpy(d + b->off + j * b->lineoffset, s + b->off + j * b->lineoffset, b->width);
}

/*
 * clear window by DMA blocks: a one-colour picture filled block by block
 * equals the painter's result, in 4:2:0 and 4:2:2 frames, clipped; the
 * blocks copied equal vpd_clrwin_copy()
 */
static void test_clrwin_blocks(void)
{
	enum { FW = 96, FH = 70 };
	static unsigned char pic[32 * 18 * 2], a[FW * FH * 2], b[FW * FH * 2], c[FW * FH * 2];
	struct vpd_clrwin_block blk[2];
	unsigned char yuv[3];
	unsigned int i, k, fmt;

	/* sizes that do not fit 32 bits come back as ~0u, over any cap (not wrapped small) */
	CHECK_EQ(vpd_clrwin_size(VPD_CLRWIN_YUV422, 0x40000000, 2), 0xffffffffu);
	CHECK_EQ(vpd_clrwin_size(VPD_CLRWIN_YUV420, 0x7ffffffe, 0x7ffffffe), 0xffffffffu);
	CHECK_EQ(vpd_clrwin_size(VPD_CLRWIN_YUV422, 65536, 32768), 0xffffffffu);
	CHECK_EQ(vpd_clrwin_size(VPD_CLRWIN_YUV420, 1920, 1080), 1920 * 1080 * 3 / 2);

	/* 4:2:0 picture (NV21), one colour: Y 81, Cr 240, Cb 90 */
	memset(pic, 81, 32 * 18);
	for (i = 0; i < 32 * 18 / 2; i += 2) {
		pic[32 * 18 + i] = 240;
		pic[32 * 18 + i + 1] = 90;
	}
	CHECK_EQ(vpd_clrwin_uniform(pic, VPD_CLRWIN_YUV420, 32, 18, yuv), 1);
	CHECK_EQ(yuv[0], 81);
	CHECK_EQ(yuv[1], 90);
	CHECK_EQ(yuv[2], 240);
	for (fmt = VPD_CLRWIN_YUV420; fmt <= VPD_CLRWIN_YUV422; fmt += 0x10) {
		for (k = 0; k < 2; k++) {
			/* (4, 2) 80x64, then (60, 40) 80x64 clipped at the right and the bottom */
			int x = k ? 60 : 4, y = k ? 40 : 2, n;

			memset(a, 0x11, sizeof(a));
			memset(b, 0x11, sizeof(b));
			CHECK_EQ(vpd_clrwin_paint(a, fmt, FW, FH, pic, VPD_CLRWIN_YUV420, 32, 18, x, y, 80, 64), 0);
			n = vpd_clrwin_blocks(fmt, FW, FH, x, y, 80, 64, yuv, blk);
			CHECK_EQ(n, fmt == VPD_CLRWIN_YUV420 ? 2 : 1);
			for (i = 0; i < (unsigned int)n; i++)
				blk_fill(b, &blk[i]);
			CHECK(!memcmp(a, b, sizeof(a)));
			memset(c, 0x22, sizeof(c));
			for (i = 0; i < (unsigned int)n; i++)
				blk_copy(c, a, &blk[i]);
			memset(b, 0x22, sizeof(b));
			CHECK_EQ(vpd_clrwin_copy(b, a, fmt, FW, FH, x, y, 80, 64), 0);
			CHECK(!memcmp(b, c, sizeof(b)));
		}
	}
	/* 4:2:2 picture (U Y V Y), one colour; then one pixel off */
	for (i = 0; i < 32 * 18 * 2; i += 4) {
		pic[i] = 90;
		pic[i + 1] = 81;
		pic[i + 2] = 240;
		pic[i + 3] = 81;
	}
	CHECK_EQ(vpd_clrwin_uniform(pic, VPD_CLRWIN_YUV422, 32, 18, yuv), 1);
	CHECK_EQ(yuv[0] * 0x10000 + yuv[1] * 0x100 + yuv[2], 81 * 0x10000 + 90 * 0x100 + 240);
	pic[7] = 82;
	CHECK_EQ(vpd_clrwin_uniform(pic, VPD_CLRWIN_YUV422, 32, 18, yuv), 0);
	pic[32 * 18 + 5] = 91;
	CHECK_EQ(vpd_clrwin_uniform(pic, VPD_CLRWIN_YUV420, 32, 18, yuv), 0);
	CHECK_EQ(vpd_clrwin_uniform(pic, 0x33, 32, 18, yuv), 0);
	CHECK_EQ(vpd_clrwin_blocks(0x33, FW, FH, 0, 0, 8, 8, NULL, blk), -1);
	CHECK_EQ(vpd_clrwin_blocks(VPD_CLRWIN_YUV420, FW, FH, FW, 0, 8, 8, NULL, blk), 0);
}

/*
 * clear window at an App's sizes: a 30x18 4:2:2 picture (Y = x + 40 * y)
 * upscaled into 80x64 at (4, 2) of a 96x70 4:2:0 frame: every pixel the
 * nearest sample (x * 30 / 80, y * 18 / 64); then the painted rectangle
 * copied into a second frame, which equals the first while the rest stays
 */
static void test_clrwin_scaled(void)
{
	enum { PW = 30, PH = 18, FW = 96, FH = 70 };
	static unsigned char pic[PW * PH * 2], a[FW * FH * 3 / 2], b[FW * FH * 3 / 2];
	unsigned int x, y, bad = 0, i;

	for (y = 0; y < PH; y++)
		for (x = 0; x < PW; x++) {
			pic[(y * PW + x) * 2 + 1] = (unsigned char)(x + 40 * y);	/* U Y V Y */
			if (!(x & 1)) {
				pic[(y * PW + x) * 2] = (unsigned char)(100 + y);
				pic[(y * PW + x) * 2 + 2] = (unsigned char)(200 - y);
			}
		}
	memset(a, 0x11, sizeof(a));
	CHECK_EQ(vpd_clrwin_paint(a, VPD_CLRWIN_YUV420, FW, FH, pic, VPD_CLRWIN_YUV422, PW, PH, 4, 2, 80, 64), 0);
	for (y = 0; y < FH; y++)
		for (x = 0; x < FW; x++) {
			int in = x >= 4 && x < 84 && y >= 2 && y < 66;
			unsigned int sx = (x - 4) * PW / 80, sy = (y - 2) * PH / 64;

			if (a[y * FW + x] != (in ? (unsigned char)(sx + 40 * sy) : 0x11))
				bad++;
		}
	CHECK_EQ(bad, 0u);
	/* chroma row 1 (frame rows 2, 3): the last row painted, 3, picture row 3 * 18 / 64 = 0 */
	CHECK_EQ(a[FW * FH + FW + 4], 200);	/* Cr first */
	CHECK_EQ(a[FW * FH + FW + 5], 100);
	CHECK_EQ(a[FW * FH + FW + 2], 0x11);
	/* the same painted in bands of 16, 16, 16 and 16 rows (and one out of range) */
	memset(b, 0x11, sizeof(b));
	for (y = 0; y < 64; y += 16)
		CHECK_EQ(vpd_clrwin_paint_rows(b, VPD_CLRWIN_YUV420, FW, FH, pic, VPD_CLRWIN_YUV422, PW, PH, 4, 2,
					       80, 64, y, y + 16), 0);
	CHECK_EQ(vpd_clrwin_paint_rows(b, VPD_CLRWIN_YUV420, FW, FH, pic, VPD_CLRWIN_YUV422, PW, PH, 4, 2, 80, 64,
				       64, 80), 0);
	CHECK(!memcmp(a, b, sizeof(a)));
	memset(b, 0x22, sizeof(b));
	CHECK_EQ(vpd_clrwin_copy(b, a, VPD_CLRWIN_YUV420, FW, FH, 4, 2, 80, 64), 0);
	for (i = 0, bad = 0; i < sizeof(a); i++) {
		unsigned int px = i < FW * FH ? i % FW : (i - FW * FH) % FW;
		unsigned int py = i < FW * FH ? i / FW : (i - FW * FH) / FW * 2;
		int in = px >= 4 && px < 84 && py >= 2 && py < 66;

		if (b[i] != (in ? a[i] : 0x22))
			bad++;
	}
	CHECK_EQ(bad, 0u);
	/* 4:2:2 frames, the rectangle clipped at the right and the bottom */
	{
		static unsigned char c[FW * FH * 2], d[FW * FH * 2];

		memset(c, 0x11, sizeof(c));
		memset(d, 0x22, sizeof(d));
		CHECK_EQ(vpd_clrwin_paint(c, VPD_CLRWIN_YUV422, FW, FH, pic, VPD_CLRWIN_YUV422, PW, PH, 60, 40, 80, 64), 0);
		/* copied in bands of 16 rows, as open_vpd's painter does */
		for (y = 0; y < 64; y += 16)
			CHECK_EQ(vpd_clrwin_copy(d, c, VPD_CLRWIN_YUV422, FW, FH, 60, 40 + y, 80, 16), 0);
		for (i = 0, bad = 0; i < sizeof(c); i++) {
			unsigned int px = i / 2 % FW, py = i / 2 / FW;
			int in = px >= 60 && py >= 40;

			if (d[i] != (in ? c[i] : 0x22) || (in && c[i] == 0x11))
				bad++;
		}
		CHECK_EQ(bad, 0u);
		CHECK_EQ(vpd_clrwin_copy(d, c, 0x33, FW, FH, 0, 0, 8, 8), -1);
		CHECK_EQ(vpd_clrwin_copy(d, c, VPD_CLRWIN_YUV422, FW, FH, FW, 0, 8, 8), 0);
	}
}

/* kflow_audioio's vg_info into the audio entries, as the vendor's vpd */
static void test_au_info(void)
{
	static unsigned char rest[1600];
	const char *vg =
		"#type  chip dev_no: kdrv_engine  sample_rate   bit_width   type,  channel_num  bitclk_ratio  queue  op_mode Description\n"
		"   RX     0      0: 0x00006000         16000          16      1,            2            32      8   master\n"
		"   LB     0      1: 0x00006011         48000          16      0,            1            32      8    slave tx(0x7001)\n"
		"   TX     0      0: 0x00007000          8000          16      0,            1            32      8    slave \n"
		"   TX     0      4: 0x00007004         48000          16      1,            2            64      8   master HDMI\n"
		"#  type: 0(mono) 1(stereo)\n";
	const unsigned char *g = rest + VPD_AU_GRAB_OFF, *r = rest + VPD_AU_RENDER_OFF;

	memset(rest, 0x55, sizeof(rest));
	vpd_au_info_build(rest, "");
	CHECK((le32(g) & 0x3ff) == 0x3ff && (le32(g + 9 * 80) & 0x3ff) == 0x3ff);
	CHECK((le32(r) & 0x3ff) == 0x3ff && (le32(r + 9 * 76) & 0x3ff) == 0x3ff);
	CHECK(le32(g + 4) == 0 && le32(r + 4) == 0);
	vpd_au_info_build(rest, vg);
	/* RX dev 0: id 0, chip 0, dev 0; engine, rate, width, stereo -> 2, chnum */
	CHECK(le32(g) == 0 && le32(g + 4) == 0x6000 && le32(g + 8) == 0);
	CHECK(le32(g + 12) == 16000 && le32(g + 16) == 16 && le32(g + 20) == 2 && le32(g + 24) == 2);
	/* the loopback after the RX rows */
	CHECK(le32(g + 80) == (1 | 1 << 14) && le32(g + 84) == 0x6011 && le32(g + 88) == 0x7001);
	CHECK(le32(g + 100) == 1 && !strcmp((const char *)g + 108, "TX(0x7001) Loopback"));
	CHECK((le32(g + 160) & 0x3ff) == 0x3ff);
	CHECK(le32(r) == 0 && le32(r + 4) == 0x7000 && le32(r + 8) == 8000 && le32(r + 16) == 1);
	CHECK(r[24] == 0);
	CHECK(le32(r + 76) == (1 | 4 << 14) && le32(r + 80) == 0x7004 && le32(r + 92) == 2 &&
	      le32(r + 96) == 2 && !strcmp((const char *)r + 100, "HDMI"));
	CHECK((le32(r + 152) & 0x3ff) == 0x3ff);
}

/*
 * VPD_PUT_COPY_MULTI_DIN entries of both vendor builds: v2.132 (NBD,
 * 176 bytes, no second fragment) converted to vpd_multi_din_t field by
 * field, the user's timestamp/flag taken from the tail as the vendor does,
 * and only fail_job_count (+104) and time_ofs (+112) written back, inside
 * each 176-byte entry: with the v2.133 stride (192) entry 1 was read from
 * entry 0's tail and the write-backs of a full array ran past its end.
 */
#define DIN_N	3

/* what do_putcp writes back into the user's array */
static void din_write_back(unsigned char *arr, const vpd_multi_din_t *m, unsigned int n)
{
	unsigned int i, esize = vpd_din_entry_size(), of, ot;

	vpd_din_out_offsets(&of, &ot);
	for (i = 0; i < n; i++) {
		memcpy(arr + i * esize + of, &m[i].din.din_buf.fail_job_count, 4);
		memcpy(arr + i * esize + ot, &m[i].din.din_buf.time_ofs, 4);
	}
}

#if !NVT_ABI_64
static void din_test_v2133(vpd_multi_din_t *m);
#endif

static void test_din_builds(void)
{
	unsigned char arr[DIN_N * sizeof(vpd_multi_din_v2132_t) + 64], ref[sizeof(arr)];
	vpd_multi_din_v2132_t *u = (vpd_multi_din_v2132_t *)arr;
	vpd_multi_din_t m[DIN_N];
	unsigned int i, k, of, ot;

#if NVT_ABI_64
	/* AArch64 (the LP64 host): v2.136, the short entry with longs, 208 bytes */
	CHECK_EQ(vpd_build, VPD_BUILD_V2136);
	CHECK_EQ(vpd_set_vendor_build("v2.134"), -1);
	/* the name only picks what 32-bit callers get */
	CHECK_EQ(vpd_set_vendor_build("v2.132"), 0);
	CHECK_EQ(vpd_compat_din_v2132, 1);
	CHECK_EQ(vpd_set_vendor_build("v2.136"), 0);
	CHECK_EQ(vpd_compat_din_v2132, 0);
	CHECK_EQ(vpd_build, VPD_BUILD_V2136);
	CHECK(!strcmp(vpd_vendor_build_name(), "v2.136, 32-bit callers v2.133"));
	CHECK_EQ(vpd_din_entry_size(), 208);
	vpd_din_out_offsets(&of, &ot);
	CHECK_EQ(of, 128);
	CHECK_EQ(ot, 136);
#else
	CHECK_EQ(vpd_build, VPD_BUILD_V2133);
	CHECK_EQ(vpd_set_vendor_build("v2.134"), -1);
	CHECK_EQ(vpd_build, VPD_BUILD_V2133);
	CHECK_EQ(vpd_set_vendor_build("v2.132"), 0);
	CHECK(!strcmp(vpd_vendor_build_name(), "v2.132"));
	CHECK_EQ(vpd_din_entry_size(), 176);
	vpd_din_out_offsets(&of, &ot);
	CHECK_EQ(of, 104);
	CHECK_EQ(ot, 112);
#endif

	for (k = 0; k < sizeof(arr); k++)
		arr[k] = (unsigned char)(k * 7 + 1);
	for (i = 0; i < DIN_N; i++) {
		u[i].din.channel_fd.line_idx = i;
		u[i].din.channel_fd.id = 0x1000 + i;
		u[i].din.bs_len = 0x2000 + i;
		u[i].din.bs_buf = 0x40000000 + i * 0x10000;
		u[i].din.time_align_by_user = 2;
		u[i].din.timeout_ms = 100 + i;
		u[i].din.din_buf.size = 0x6c000;
		u[i].din.din_buf.priv = 0x77 + i;
		u[i].din.reserved[0] = 0x89abcdef;
		u[i].din.reserved[1] = 0x10 + i;
		u[i].din.reserved[2] = 0x55 + i;
		u[i].din.reserved[4] = 0x99 + i;
	}
	memcpy(ref, arr, sizeof(arr));
	for (i = 0; i < DIN_N; i++)
		vpd_din_from_user(&m[i], arr + i * vpd_din_entry_size());
	for (i = 0; i < DIN_N; i++) {
		const vpd_put_copy_din_t *d = &m[i].din;

		CHECK_EQ(d->channel_fd.line_idx, (int)i);
		CHECK_EQ(d->channel_fd.id, (int)(0x1000 + i));
		CHECK_EQ(d->bs_len, 0x2000 + i);
		CHECK_EQ(d->bs_buf, 0x40000000 + i * 0x10000);
		CHECK_EQ(d->time_align_by_user, 2);
		CHECK_EQ(d->timeout_ms, (int)(100 + i));
		CHECK_EQ(d->din_buf.size, 0x6c000);
		CHECK_EQ(d->din_buf.total, 0x6c000);
		CHECK_EQ(d->din_buf.va2, 0);
		CHECK_EQ(d->din_buf.pa2, 0);
		CHECK_EQ(d->din_buf.size2, 0);
		CHECK_EQ(d->din_buf.priv, 0x77 + i);
		CHECK(d->din_buf.ap_timestamp == ((unsigned long long)(0x10 + i) << 32 | 0x89abcdef));
		CHECK_EQ(d->din_buf.user_flag, 0x55 + i);
		CHECK_EQ(d->din_buf.reserved, 0x99 + i);
		CHECK(!memcmp(m[i].user_private, u[i].user_private, sizeof(m[i].user_private)));
	}
	/* back: the two words of each entry, nothing else, nothing past the array */
	for (i = 0; i < DIN_N; i++) {
		m[i].din.din_buf.fail_job_count = 0xf0 + i;
		m[i].din.din_buf.time_ofs = 0xe0 + i;
	}
	din_write_back(arr, m, DIN_N);
	for (i = 0; i < DIN_N; i++) {
		CHECK_EQ(u[i].din.din_buf.fail_job_count, 0xf0 + i);
		CHECK_EQ(u[i].din.din_buf.time_ofs, 0xe0 + i);
		u[i].din.din_buf.fail_job_count = ((vpd_multi_din_v2132_t *)ref)[i].din.din_buf.fail_job_count;
		u[i].din.din_buf.time_ofs = ((vpd_multi_din_v2132_t *)ref)[i].din.din_buf.time_ofs;
	}
	CHECK(!memcmp(arr, ref, sizeof(arr)));
#if !NVT_ABI_64
	din_test_v2133(m);
#endif
}

#if !NVT_ABI_64
static void din_test_v2133(vpd_multi_din_t *m)
{
	unsigned char arr2[DIN_N * 192];
	vpd_multi_din_t *a = (vpd_multi_din_t *)arr2;
	unsigned int i, of, ot;

	/* v2.133: the entry as it is, the same tail copies, +120 and +128 */
	CHECK_EQ(vpd_set_vendor_build(NULL), 0);
	CHECK_EQ(vpd_din_entry_size(), 192);
	vpd_din_out_offsets(&of, &ot);
	CHECK_EQ(of, 120);
	CHECK_EQ(ot, 128);
	memset(arr2, 0, sizeof(arr2));
	for (i = 0; i < DIN_N; i++) {
		a[i].din.channel_fd.id = 0x2000 + i;
		a[i].din.din_buf.va2 = 0x5000;
		a[i].din.din_buf.size2 = 0x100;
		a[i].din.reserved[0] = 1;
		a[i].din.reserved[2] = 3;
	}
	for (i = 0; i < DIN_N; i++)
		vpd_din_from_user(&m[i], arr2 + i * 192);
	CHECK_EQ(m[2].din.channel_fd.id, 0x2002);
	CHECK_EQ(m[2].din.din_buf.va2, 0x5000);
	CHECK_EQ(m[2].din.din_buf.size2, 0x100);
	CHECK(m[2].din.din_buf.ap_timestamp == 1);
	CHECK_EQ(m[2].din.din_buf.user_flag, 3);
	m[1].din.din_buf.fail_job_count = 7;
	din_write_back(arr2, m, DIN_N);
	CHECK_EQ(a[1].din.din_buf.fail_job_count, 7);
}
#endif

#if !NVT_ABI_64
/* the AArch32 build: the v2.132 trigger layouts (60-byte buffers) expanded and back */
static void test_usr_v2132(void)
{
	static const unsigned short bufs[] = {
		offsetof(usr_proc_trigger_decode_t, in_bs_buffer),
		offsetof(usr_proc_trigger_decode_t, out_frame_buffer),
		offsetof(usr_proc_trigger_decode_t, vps_buffer),
		offsetof(usr_proc_trigger_decode_t, sps_buffer),
		offsetof(usr_proc_trigger_decode_t, pps_buffer),
		offsetof(usr_proc_trigger_decode_t, ref_frame_buffer),
	};
	static const unsigned short lcd_buf[] = { 4 };
	unsigned int u[440 / 4], back[440 / 4], w;
	usr_proc_trigger_decode_t d;
	usr_proc_trigger_lcd_t l;
	usr_buffer_info_t b;
	int i;

	/* what libhdal of the NBD build sends: fd, bs {ddr, pa, va, size, pa2..}, out ... */
	for (i = 0; i < 440 / 4; i++)
		u[i] = 0x1000 + i;
	vpd_usr_from_v2132(&d, sizeof(d), u, sizeof(u), bufs, 6);
	CHECK_EQ(d.fd, 0x1000u);
	memcpy(&b, &d.in_bs_buffer, sizeof(b));
	CHECK_EQ(b.addr_pa, 0x1002u);
	CHECK_EQ(b.size, 0x1004);
	CHECK_EQ(b.reserved, 0u);
	CHECK_EQ(b.addr_pa2, 0x1005u);
	CHECK_EQ(b.size2, 0x1007);
	memcpy(&b, &d.out_frame_buffer, sizeof(b));
	CHECK_EQ((unsigned int)b.ddr_id, 0x1000u + 64 / 4);	/* v2.132 +64 */
	CHECK_EQ(b.addr_pa, 0x1000u + 68 / 4);
	CHECK_EQ(b.addr_pa2, 0x1000u + 80 / 4);
	memcpy(&w, (char *)&d + offsetof(usr_proc_trigger_decode_t, decoded_out_frame_info), 4);
	CHECK_EQ(w, 0x1000u + 364 / 4);				/* frame info: v2.132 +364 */
	CHECK_EQ(d.queue_handle, 0x1000u + 428 / 4);
	CHECK_EQ(d.p_user_data, 0x1000u + 432 / 4);
	vpd_usr_to_v2132(back, sizeof(back), &d, sizeof(d), bufs, 6);
	CHECK_EQ(memcmp(back, u, 436), 0);

	/* the display trigger: same size in both builds, fields 4 bytes earlier in v2.132 */
	memset(u, 0, sizeof(u));
	u[0] = 0x60000000;
	u[2] = 0x19000000;				/* addr_pa */
	u[64 / 4] = 0x10;				/* in_frame_info.type */
	u[132 / 4] = 30;				/* src_fps */
	u[180 / 4] = 0xabcd;				/* queue_handle */
	u[184 / 4] = 0x7b;				/* p_user_data */
	vpd_usr_from_v2132(&l, sizeof(l), u, sizeof(l), lcd_buf, 1);
	CHECK_EQ(l.fd, 0x60000000u);
	CHECK_EQ(l.in_frame_buffer.addr_pa, 0x19000000u);
	CHECK_EQ(l.in_frame_info.type, 0x10u);
	CHECK_EQ(l.lcd_param.src_fps, 30);
	CHECK_EQ(l.queue_handle, 0xabcdu);
	CHECK_EQ(l.p_user_data, 0x7bu);

	/* the capture trigger: 216 bytes in v2.132, the fields after the buffer 4 bytes earlier */
	{
		static const unsigned short cap_buf[] = { 4 };
		unsigned int c[216 / 4];
		usr_proc_trigger_capture_t t;

		memset(c, 0, sizeof(c));
		c[0] = 0x10004001;			/* fd */
		c[2] = 0x19000000;			/* addr_pa */
		c[16 / 4] = 0xbf400;			/* size */
		c[64 / 4] = 0x10;			/* out_frame_info.type */
		c[128 / 4] = 1280;			/* src_bg_dim.w */
		c[148 / 4] = 1;				/* scale.enable */
		c[184 / 4] = 2;				/* flip_mode */
		c[196 / 4] = 1;				/* cap_method */
		c[208 / 4] = 0xabcd;			/* queue_handle */
		c[212 / 4] = 0x7c;			/* p_user_data */
		vpd_usr_from_v2132(&t, sizeof(t), c, sizeof(c), cap_buf, 1);
		CHECK_EQ(t.fd, 0x10004001u);
		CHECK_EQ(t.out_frame_buffer.addr_pa, 0x19000000u);
		CHECK_EQ(t.out_frame_buffer.size, 0xbf400);
		CHECK_EQ(t.out_frame_info.type, 0x10u);
		CHECK_EQ(t.src_bg_dim.w, 1280);
		CHECK_EQ(t.scale.enable, 1);
		CHECK_EQ(t.flip_mode, 2u);
		CHECK_EQ(t.cap_method, 1u);
		CHECK_EQ(t.queue_handle, 0xabcdu);
		CHECK_EQ(t.p_user_data, 0x7cu);
	}

	/* the audio triggers: 96 bytes in v2.132 (what the NBD libhdal's audioout pushes) */
	{
		static const unsigned short au_buf[] = { 4 };
		unsigned int a[96 / 4];
		usr_proc_trigger_au_render_t r;
		usr_proc_trigger_au_grab_t g;

		memset(a, 0, sizeof(a));
		a[0] = 0x80000000;			/* fd */
		a[2] = 0x11b00000;			/* addr_pa */
		a[16 / 4] = 0x800;			/* size */
		a[64 / 4] = 1;				/* ch_bmp */
		a[68 / 4] = 8000;			/* sample_rate */
		a[72 / 4] = 16;				/* bit_width */
		a[76 / 4] = 1;				/* mode */
		a[80 / 4] = 1;				/* codec_type */
		a[84 / 4] = 0xabcd;			/* queue_handle */
		a[88 / 4] = 0xea;			/* p_user_data */
		vpd_usr_from_v2132(&r, sizeof(r), a, sizeof(a), au_buf, 1);
		CHECK_EQ(r.fd, 0x80000000u);
		CHECK_EQ(r.in_frame_buffer.addr_pa, 0x11b00000u);
		CHECK_EQ(r.in_frame_buffer.size, 0x800);
		CHECK_EQ(r.au_render_param.channel_bmp, 1u);
		CHECK_EQ(r.au_render_param.sample_rate, 8000u);
		CHECK_EQ(r.au_render_param.bit_width, 16u);
		CHECK_EQ(r.au_render_param.codec_type, 1u);
		CHECK_EQ(r.queue_handle, 0xabcdu);
		CHECK_EQ(r.p_user_data, 0xeau);
		CHECK_EQ(r.is_cb_put_queue, 0);

		a[0] = 0x81000000;
		a[84 / 4] = 320;			/* frame_samples */
		a[88 / 4] = 0xabcd;			/* queue_handle */
		a[92 / 4] = 0x5a;			/* p_user_data */
		vpd_usr_from_v2132(&g, sizeof(g), a, sizeof(a), au_buf, 1);
		CHECK_EQ(g.fd, 0x81000000u);
		CHECK_EQ(g.out_frame_buffer.size, 0x800);
		CHECK_EQ(g.au_grab_param.sample_rate, 8000u);
		CHECK_EQ(g.au_grab_param.frame_samples, 320u);
		CHECK_EQ(g.queue_handle, 0xabcdu);
		CHECK_EQ(g.p_user_data, 0x5au);
	}
}

/* the encoder's v2.132 structures: what the NBD libhdal sends and reads */
static void test_enc_v2132(void)
{
	unsigned int u[744 / 4], k[42];
	unsigned char o[232];
	usr_proc_trigger_adv_encode_t t;
	vpd_get_copy_dout_t d, d2;
	vpd_dout_bs_t bs;
	usr_buffer_info_t b;
	int i;

	for (i = 0; i < 744 / 4; i++)
		u[i] = 0x2000 + i;
	vpd_enc_from_v2132(&t, u);
	CHECK_EQ(t.fd, 0x2000u);
	memcpy(&b, &t.max_out_bs_buffer, sizeof(b));
	CHECK_EQ(b.addr_pa, 0x2000u + 68 / 4);
	CHECK_EQ(b.size, (int)(0x2000u + 76 / 4));
	CHECK_EQ(t.in_frame_info.dim.w, (int)(0x2000u + 128 / 4));
	CHECK_EQ(t.enc_type, 0x2000u + 248 / 4);
	CHECK_EQ(t.force_keyframe, 0u);
	CHECK_EQ(t.reserved67, 0x2000u + 252 / 4);		/* src_framerate */
	CHECK_EQ(t.jpeg_fps_ratio, 0x2000u + 256 / 4);
	CHECK_EQ(t.h26x.ver, 0x2000u + 260 / 4);
	CHECK_EQ((unsigned int)t.out_bs_length, 0x2000u + VPD_V2132_ENC_OUT_OFS / 4);
	CHECK_EQ(t.queue_handle, 0x2000u + 736 / 4);
	CHECK_EQ(t.p_user_data, 0x2000u + 740 / 4);

	memset(&bs, 0, sizeof(bs));
	bs.bs_len = 1000;
	bs.bs2_len = 24;
	bs.codec = 1;
	bs.bitstream_type = 2;
	bs.timestamp = 0x123456789ull;
	bs.sps_offset = 4;
	bs.pps_offset = 20;
	bs.vps_offset = 0xffffffff;
	bs.bs_offset = 30;
	bs.qp_value = 26;
	bs.motion_ratio = 7;
	bs.priv = 99;
	vpd_bs_to_v2132(k, &bs);
	CHECK_EQ(k[3], 1024u);
	CHECK_EQ(k[5], 1u);
	CHECK_EQ(k[6], 2u);
	CHECK_EQ(k[10], 0x23456789u);
	CHECK_EQ(k[11], 1u);
	CHECK_EQ(k[16], 4u);
	CHECK_EQ(k[17], 20u);
	CHECK_EQ(k[18], 0xffffffffu);
	CHECK_EQ(k[19], 30u);
	CHECK_EQ(k[37], 26u);
	CHECK_EQ(k[39], 7u);
	CHECK_EQ(k[40], 99u);

	memset(&d, 0, sizeof(d));
	d.channel_fd.line_idx = 3;
	d.channel_fd.id = 0x10002;
	d.bs = bs;
	d.bs_buf_len = 4096;
	d.bs_buf = 0x7e000000;
	d.retval = -2;
	d.priv = 5;
	vpd_dout_to_v2132(o, &d);
	CHECK_EQ(*(unsigned int *)(o + 4), 0x10002u);
	CHECK_EQ(*(unsigned int *)(o + 20 + 12), 1024u);	/* k3 at libhdal's +244 - 224 */
	CHECK_EQ(*(unsigned int *)(o + 188), 4096u);
	CHECK_EQ(*(unsigned int *)(o + 192), 0x7e000000u);
	CHECK_EQ(*(int *)(o + 208), -2);			/* libhdal's +432 */
	vpd_dout_from_v2132(&d2, o);
	CHECK_EQ(d2.channel_fd.line_idx, 3);
	CHECK_EQ(d2.channel_fd.id, 0x10002);
	CHECK_EQ(d2.bs_buf_len, 4096u);
	CHECK_EQ(d2.bs_buf, 0x7e000000u);
	CHECK_EQ(d2.priv, 5);
}

#endif

/* clear window: a picture scaled into a rectangle of a 4:2:0 and a 4:2:2 frame */
static void test_clrwin(void)
{
	unsigned char pic[8 * 4 * 2], f420[16 * 8 * 3 / 2], f422[16 * 8 * 2];
	unsigned int x, y;

	CHECK_EQ(vpd_clrwin_size(VPD_CLRWIN_YUV420, 16, 8), 192u);
	CHECK_EQ(vpd_clrwin_size(VPD_CLRWIN_YUV422, 16, 8), 256u);
	CHECK_EQ(vpd_clrwin_size(0x33, 16, 8), 0u);
	/* an 8x4 4:2:0 picture (NV21: Cr first): Y = 10 + x + 10 * y, Cr 200, Cb 100 */
	for (y = 0; y < 4; y++)
		for (x = 0; x < 8; x++)
			pic[y * 8 + x] = 10 + x + 10 * y;
	for (x = 0; x < 16; x += 2) {
		pic[32 + x] = 200;
		pic[32 + x + 1] = 100;
	}
	memset(f420, 0x55, sizeof(f420));
	/* into (3, 1) 9x5: made (2, 0) 8x4, the picture at its own size */
	CHECK_EQ(vpd_clrwin_paint(f420, VPD_CLRWIN_YUV420, 16, 8, pic, VPD_CLRWIN_YUV420, 8, 4, 3, 1, 9, 5), 0);
	CHECK_EQ(f420[0 * 16 + 2], 10);
	CHECK_EQ(f420[3 * 16 + 9], 10 + 7 + 30);
	CHECK_EQ(f420[0 * 16 + 1], 0x55);
	CHECK_EQ(f420[0 * 16 + 10], 0x55);
	CHECK_EQ(f420[4 * 16 + 2], 0x55);
	CHECK_EQ(f420[128 + 2], 200);
	CHECK_EQ(f420[128 + 3], 100);
	CHECK_EQ(f420[128 + 16 + 9], 100);
	CHECK_EQ(f420[128 + 0], 0x55);
	CHECK_EQ(f420[128 + 2 * 16 + 2], 0x55);
	/* doubled into a 4:2:2 frame (U Y V Y), clipped at the right edge */
	memset(f422, 0x55, sizeof(f422));
	CHECK_EQ(vpd_clrwin_paint(f422, VPD_CLRWIN_YUV422, 16, 8, pic, VPD_CLRWIN_YUV420, 8, 4, 4, 0, 16, 8), 0);
	CHECK_EQ(f422[4 * 2 + 0], 100);		/* pixel 4: U */
	CHECK_EQ(f422[4 * 2 + 1], 10);		/* Y of picture pixel 0 */
	CHECK_EQ(f422[4 * 2 + 2], 200);		/* V */
	CHECK_EQ(f422[5 * 2 + 1], 10);		/* pixel 5: picture pixel 0 again */
	CHECK_EQ(f422[6 * 2 + 1], 11);
	CHECK_EQ(f422[7 * 16 * 2 + 15 * 2 + 1], 10 + 5 + 30);	/* (15, 7): picture (5, 3) */
	CHECK_EQ(f422[3 * 2 + 1], 0x55);
	/* back from 4:2:2 into 4:2:0 */
	memset(f420, 0x55, sizeof(f420));
	CHECK_EQ(vpd_clrwin_paint(f420, VPD_CLRWIN_YUV420, 16, 8, f422, VPD_CLRWIN_YUV422, 16, 8, 0, 0, 16, 8), 0);
	CHECK_EQ(f420[7 * 16 + 15], 10 + 5 + 30);
	CHECK_EQ(f420[0], 0x55);
	CHECK_EQ(f420[128 + 4], 200);		/* Cr first again */
	CHECK_EQ(f420[128 + 5], 100);
	CHECK_EQ(vpd_clrwin_paint(f420, 0x33, 16, 8, pic, VPD_CLRWIN_YUV420, 8, 4, 0, 0, 8, 4), -1);
	test_clrwin_scaled();
	test_clrwin_blocks();
}

#if NVT_ABI_64
/* the AArch32 layouts for 32-bit callers (vpd_compat_lib.c), on this LP64 host */
static void cput32(void *b, unsigned int off, unsigned int v)
{
	memcpy((char *)b + off, &v, 4);
}

static unsigned int get32c(const void *b, unsigned int off)
{
	unsigned int v;

	memcpy(&v, (const char *)b + off, 4);
	return v;
}

static void test_compat(void)
{
	unsigned int i, len64;
	unsigned char c32[224], o32[224];
	usr_proc_trigger_capture_t t;
	unsigned char g32[4096], *g64;
	vpd_multi_din_v2132_t d;
	unsigned char e32[192];
	vpd_pull_t pl;
	unsigned char p32[VPD32_PULL];
	vpd_dout_bs_t bs;

	/* every converted command: both sizes against both numbers */
	for (i = 0; i < vpd_compat_ncmds; i++) {
		const struct vpd_compat_cmd *c = &vpd_compat_cmds[i];

		CHECK_EQ(vpd_seg_size(c->seg, 0), c->size32);
		CHECK_EQ(vpd_seg_size(c->seg, 1), _IOC_SIZE(c->cmd));
		CHECK(vpd_compat_find(vpd_compat_cmd32(c)) == c);
	}
	CHECK_EQ(vpd_compat_cmd32(vpd_compat_find(0xc168550a)), 0xc168550a);	/* TRIGGER_VPE */
	CHECK(vpd_compat_find(0xc2f85511) != NULL);				/* ADV_ENCODE */
	CHECK(vpd_compat_find(0xc1005616) != NULL);				/* GET_VG_BUFFER */
	CHECK_EQ(vpd_seg_size(vpd_seg_mdout, 0), 480);
	CHECK_EQ(vpd_seg_size(vpd_seg_mdout, 1), sizeof(vpd_multi_dout_t));
	CHECK_EQ(vpd_seg_size(vpd_seg_pollobj, 0), 56);
	CHECK_EQ(vpd_seg_size(vpd_seg_pollobj, 1), sizeof(vpd_poll_obj_t));
	CHECK_EQ(vpd_seg_size(vpd_seg_sig, 0), 64);
	CHECK_EQ(vpd_seg_size(vpd_seg_sig, 1), sizeof(vpd_sig_info_t));
	CHECK_EQ(vpd_seg_size(vpd_seg_h26x, 0), 468);
	CHECK_EQ(vpd_seg_size(vpd_seg_h26x, 1), sizeof(h26x_param_set));

	/* a capture trigger at its AArch32 offsets */
	memset(c32, 0, sizeof(c32));
	cput32(c32, 0, 0x10000003);		/* fd */
	cput32(c32, 4, 1);			/* out buffer: ddr_id */
	cput32(c32, 8, 0x1000000);		/* addr_pa */
	cput32(c32, 16, 0x5000);			/* size */
	cput32(c32, 24, 0x2000000);		/* addr_pa2 */
	memcpy(c32 + 36, "pool", 5);		/* pool_name */
	cput32(c32, 68, 0x10);			/* frame info type */
	cput32(c32, 188, 2);			/* flip_mode */
	cput32(c32, 212, 5);			/* queue_handle */
	cput32(c32, 216, 0xbeef);		/* p_user_data */
	memset(&t, 0xa5, sizeof(t));
	memset(&t, 0, sizeof(t));
	vpd_seg_in(vpd_compat_find(0xc0e0550e)->seg, c32, &t);
	CHECK_EQ(t.fd, 0x10000003);
	CHECK_EQ(t.out_frame_buffer.ddr_id, 1);
	CHECK_EQ(t.out_frame_buffer.addr_pa, 0x1000000);
	CHECK_EQ(t.out_frame_buffer.size, 0x5000);
	CHECK_EQ(t.out_frame_buffer.addr_pa2, 0x2000000);
	CHECK(!strcmp(t.out_frame_buffer.pool_name, "pool"));
	CHECK_EQ(t.out_frame_info.type, 0x10);
	CHECK_EQ(t.flip_mode, 2);
	CHECK_EQ(t.queue_handle, 5);
	CHECK_EQ(t.p_user_data, 0xbeef);
	memcpy(o32, c32, sizeof(o32));
	memset(c32, 0, sizeof(c32));
	vpd_seg_out(vpd_compat_find(0xc0e0550e)->seg, &t, c32);
	CHECK(!memcmp(c32, o32, sizeof(c32)));

	/* an encode trigger: the parameter set's usr_qp and param_ver, the tail */
	{
		static unsigned char e32b[760];
		static usr_proc_trigger_adv_encode_t te;

		memset(e32b, 0, sizeof(e32b));
		cput32(e32b, 276 + 172, 1);		/* h26x.usr_qp.enable */
		cput32(e32b, 276 + 176, 0x7000000);	/* h26x.usr_qp.qp_map_addr */
		cput32(e32b, 276 + 180, 2);		/* h26x.slice_split.enable */
		cput32(e32b, 740, 9);			/* h26x.param_ver */
		cput32(e32b, 744, 100);			/* out_bs_length */
		cput32(e32b, 752, 6);			/* queue_handle */
		memset(&te, 0, sizeof(te));
		vpd_seg_in(vpd_compat_find(0xc2f85511)->seg, e32b, &te);
		CHECK_EQ(te.h26x.usr_qp.enable, 1);
		CHECK_EQ(te.h26x.usr_qp.qp_map_addr, 0x7000000);
		CHECK_EQ(te.h26x.slice_split.enable, 2);
		CHECK_EQ(te.h26x.param_ver, 9);
		CHECK_EQ(te.out_bs_length, 100);
		CHECK_EQ(te.queue_handle, 6);
	}

	/*
	 * a graph: a capture and an h26x entity chained, a vpe off the chain,
	 * one line with two links (capture -> h26x, capture -> vpe)
	 */
	memset(g32, 0, sizeof(g32));
	/* the header's offsets as the segment list moves them */
	cput32(g32, VPD32_GRAPH_ENTITY_OFFS, 0x1111);
	cput32(g32, VPD32_GRAPH_LINE_OFFS, 0x2222);
	cput32(g32, VPD32_GRAPH_LEN, 0x3333);
	cput32(g32, VPD32_GRAPH_TYPE, 0x4444);
	{
		vpd_graph_t gh;

		memset(&gh, 0, sizeof(gh));
		vpd_seg_in(vpd_seg_graph, g32, &gh);
		CHECK_EQ(gh.entity_offs, 0x1111);
		CHECK_EQ(gh.line_offs, 0x2222);
		CHECK_EQ(gh.len, 0x3333);
		CHECK_EQ(gh.type, 0x4444);
	}
	memset(g32, 0, sizeof(g32));
	cput32(g32, VPD32_GRAPH_TYPE, GRAPH_ENCODE);
	{
		unsigned int e1 = VPD32_GRAPH, e2 = e1 + 8 + VPD32_ENTITY + 128;
		unsigned int e3 = e2 + 8 + VPD32_ENTITY + 732, l1 = e3 + 8 + VPD32_ENTITY + 264;
		unsigned int len32 = l1 + 16 + 16, need;
		unsigned int *o64 = malloc(VPD_COMPAT_GRAPH_SCRATCH(len32));
		struct vpd_compat_err err;

		CHECK(len32 <= sizeof(g32));
		cput32(g32, e1, VPD_ENTITY_MAGIC_NUM);
		cput32(g32, e1 + 4, e2);
		cput32(g32, e1 + 8, VPD_CAP_ENTITY_TYPE);
		cput32(g32, e1 + 8 + 508, 0x10000001);	/* sn */
		cput32(g32, e2, VPD_ENTITY_MAGIC_NUM);
		cput32(g32, e2 + 8, VPD_H26X_ENC_ENTITY_TYPE);
		cput32(g32, e2 + 8 + 508, 0x31000002);
		/* h26x data: param set ver and param_ver (AArch32 offset 464) */
		cput32(g32, e2 + 8 + VPD32_ENTITY + 264, VIDEOENC_PARAM_H_VER);
		cput32(g32, e2 + 8 + VPD32_ENTITY + 264 + 464, 77);
		cput32(g32, e3, VPD_ENTITY_MAGIC_NUM);
		cput32(g32, e3 + 8, VPD_VPE_1_ENTITY_TYPE);
		cput32(g32, e3 + 8 + 508, 0x20000003);
		cput32(g32, e3 + 8 + VPD32_ENTITY + 260, 55);	/* sub_ratio_thld */
		cput32(g32, l1, VPD_LINE_MAGIC_NUM);
		cput32(g32, l1 + 8, 0);
		cput32(g32, l1 + 12, 2);
		cput32(g32, l1 + 16, e1);
		cput32(g32, l1 + 20, e2);
		cput32(g32, l1 + 24, e1);
		cput32(g32, l1 + 28, e3);
		cput32(g32, VPD32_GRAPH_ENTITY_OFFS, e1);
		cput32(g32, VPD32_GRAPH_LINE_OFFS, l1);
		cput32(g32, VPD32_GRAPH_LEN, len32);
		/* measured, then converted */
		CHECK_EQ(vpd_compat_graph(g32, len32, o64, NULL, 0, &need, &err), 0);
		CHECK_EQ(need, sizeof(vpd_graph_t) + 3 * (8 + sizeof(vpd_entity_t)) +
			 sizeof(vpd_cap_entity_t) + sizeof(vpd_h26x_enc_entity_t) +
			 sizeof(vpd_vpe_1_entity_t) + 16 + 16);
		g64 = calloc(1, need);
		CHECK_EQ(vpd_compat_graph(g32, len32, o64, g64, need, &len64, &err), 0);
		CHECK_EQ(len64, need);
		CHECK_EQ(vpd_graph_check(g64, len64, 16), 2);	/* the chain */
		{
			vpd_entity_t *a = vpd_graph_next_entity(g64, NULL);
			vpd_entity_t *b = vpd_graph_next_entity(g64, a);
			struct vpd_line ln;
			vpd_h26x_enc_entity_t *h = vpd_entity_data(b);
			vpd_vpe_1_entity_t *v;

			CHECK_EQ(a->type, VPD_CAP_ENTITY_TYPE);
			CHECK_EQ(a->sn, 0x10000001);
			CHECK_EQ(b->type, VPD_H26X_ENC_ENTITY_TYPE);
			CHECK(vpd_graph_next_entity(g64, b) == NULL);
			CHECK_EQ(h->hdal_params.ver, VIDEOENC_PARAM_H_VER);
			CHECK_EQ(h->hdal_params.param_ver, 77);
			CHECK_EQ(vpd_graph_next_line(g64, &ln, 1), 1);
			CHECK_EQ(ln.link_nr, 2);
			CHECK(ln.in[0] == a && ln.out[0] == b && ln.in[1] == a);
			CHECK_EQ(ln.out[1]->type, VPD_VPE_1_ENTITY_TYPE);
			CHECK_EQ(ln.out[1]->sn, 0x20000003);
			v = vpd_entity_data(ln.out[1]);
			CHECK_EQ(v->sub_ratio_thld, 55);
		}
		/* too little room is refused, not overrun */
		CHECK_EQ(vpd_compat_graph(g32, len32, o64, g64, need - 8, &len64, &err), -1);
		/* the refusals say which check failed, at the caller's offset */
		cput32(g32, VPD32_GRAPH_ENTITY_OFFS, e1 + 8);	/* no entity head there */
		CHECK_EQ(vpd_compat_graph(g32, len32, o64, NULL, 0, &need, &err), -1);
		CHECK(!strcmp(err.what, "entity magic"));
		CHECK_EQ(err.at, e1 + 8);
		CHECK_EQ(err.val, VPD_CAP_ENTITY_TYPE);
		cput32(g32, VPD32_GRAPH_ENTITY_OFFS, l1);	/* the line, at the end */
		CHECK_EQ(vpd_compat_graph(g32, len32, o64, NULL, 0, &need, &err), -1);
		CHECK(!strcmp(err.what, "entity offset outside the description"));
		CHECK_EQ(err.at, VPD32_GRAPH_ENTITY_OFFS);
		cput32(g32, VPD32_GRAPH_ENTITY_OFFS, e1);
		cput32(g32, e1 + 4, e1);			/* a broken chain */
		CHECK_EQ(vpd_compat_graph(g32, len32, o64, NULL, 0, &need, &err), -1);
		CHECK(!strcmp(err.what, "entity chain does not move forward"));
		CHECK_EQ(err.at, e1 + 4);
		cput32(g32, e1 + 4, e2);
		cput32(g32, l1 + 28, e3 + 4);			/* a link to no entity */
		CHECK_EQ(vpd_compat_graph(g32, len32, o64, NULL, 0, &need, &err), -1);
		CHECK(!strcmp(err.what, "entity magic"));
		cput32(g32, l1 + 28, len32);			/* past the end */
		CHECK_EQ(vpd_compat_graph(g32, len32, o64, NULL, 0, &need, &err), -1);
		CHECK(!strcmp(err.what, "entity offset outside the description"));
		CHECK_EQ(err.at, l1 + 28);
		cput32(g32, l1 + 28, e3);
		cput32(g32, VPD32_GRAPH_LEN, len32 - 4);
		CHECK_EQ(vpd_compat_graph(g32, len32, o64, NULL, 0, &need, &err), -1);
		CHECK(!strcmp(err.what, "len is not the size copied"));
		cput32(g32, VPD32_GRAPH_LEN, len32);
		/* offsets near 4 GiB do not wrap past the checks */
		cput32(g32, l1 + 28, 0xfffffe00);
		CHECK_EQ(vpd_compat_graph(g32, len32, o64, NULL, 0, &need, &err), -1);
		CHECK(!strcmp(err.what, "entity offset outside the description"));
		cput32(g32, l1 + 28, e3);
		cput32(g32, VPD32_GRAPH_LINE_OFFS, 0xfffffff8);
		CHECK_EQ(vpd_compat_graph(g32, len32, o64, NULL, 0, &need, &err), -1);
		CHECK(!strcmp(err.what, "line offset outside the description"));
		cput32(g32, VPD32_GRAPH_LINE_OFFS, l1);
		CHECK_EQ(vpd_compat_graph(g32, len32, o64, NULL, 0, &need, &err), 0);
		((vpd_graph_t *)g64)->entity_offs = 0xfffffe00;
		CHECK(vpd_graph_check(g64, len64, 16) < 0);
		free(g64);
		free(o64);
	}

	/* datain entries of both AArch32 builds */
	memset(e32, 0, sizeof(e32));
	cput32(e32, 52, 0x1001);		/* channel_fd.id */
	cput32(e32, 68, 0x800);		/* bs_len */
	cput32(e32, 72, 0x40000000);	/* bs_buf */
	cput32(e32, 136, 0x11);		/* v2.132: reserved[0] */
	vpd_compat_din_in(e32, 1, &d);
	CHECK_EQ(d.din.channel_fd.id, 0x1001);
	CHECK_EQ(d.din.bs_len, 0x800);
	CHECK_EQ(d.din.bs_buf, 0x40000000);
	CHECK_EQ(d.din.reserved[0], 0x11);
	cput32(e32, 152, 0x22);		/* v2.133: reserved[0] */
	vpd_compat_din_in(e32, 0, &d);
	CHECK_EQ(d.din.reserved[0], 0x22);
	d.din.din_buf.fail_job_count = 3;
	d.din.din_buf.time_ofs = 4;
	vpd_compat_din_out(&d, 1, e32);
	CHECK_EQ(get32c(e32, 104), 3);
	CHECK_EQ(get32c(e32, 112), 4);

	/* a pulled bitstream: the AArch32 head */
	memset(&pl, 0, sizeof(pl));
	memset(&bs, 0, sizeof(bs));
	bs.bs_len = 1234;
	bs.new_bs = 8;
	bs.checksum = 9;
	bs.motion_ratio = 5;
	memcpy(pl.bs, &bs, sizeof(pl.bs));
	pl.ddr_id = 1;
	pl.bs_pa = 0x3000000;
	pl.bs_len = 1234;
	memset(p32, 0, sizeof(p32));
	vpd_compat_pull_out(&pl, p32);
	CHECK_EQ(get32c(p32, 48 + 20), 1234);	/* bs.bs_len */
	CHECK_EQ(get32c(p32, 48 + 36), 8);	/* bs.new_bs */
	CHECK_EQ(get32c(p32, 48 + 56), 9);	/* bs.checksum */
	CHECK_EQ(get32c(p32, 48 + 180), 5);	/* bs.motion_ratio */
	CHECK_EQ(get32c(p32, 236), 0x3000000);
	CHECK_EQ(get32c(p32, 240), 1234);
	CHECK_EQ(get32c(p32, 244), 0);
	CHECK_EQ(get32c(p32, 248), 0);
	/* a wrapped one: its rest in bs and in the head's bs2_pa / bs2_len */
	bs.bs2_pa = 0x3100000;
	bs.bs2_len = 66;
	memcpy(pl.bs, &bs, sizeof(pl.bs));
	vpd_compat_pull_out(&pl, p32);
	CHECK_EQ(get32c(p32, 48 + 28), 0x3100000);	/* bs.bs2_pa */
	CHECK_EQ(get32c(p32, 48 + 32), 66);		/* bs.bs2_len */
	CHECK_EQ(get32c(p32, 244), 0x3100000);
	CHECK_EQ(get32c(p32, 248), 66);
}

/* 32-bit callers of the v2.132 build (vendor_build=v2.132) through their v2.133 images */
static void test_compat_v2132(void)
{
	static unsigned int u[744 / 4];
	static unsigned char b32[VPD32_ENC], raw[456], e[VPD32_MULTI_DOUT], o[456];
	const struct vpd_compat_v2132 *x;
	const struct vpd_compat_cmd *c;
	usr_proc_trigger_decode_t dt;
	usr_proc_trigger_adv_encode_t et;
	vpd_vg_buffer_t vg;
	vpd_get_copy_dout_t dout;
	vpd_pull_t pl;
	unsigned int i;

	/* the table: v2.132 numbers, each expanding into its v2.133 command */
	for (i = 0; i < vpd_compat_v2132_ncmds; i++) {
		x = &vpd_compat_v2132_cmds[i];
		c = vpd_compat_find_native(x->cmd);
		CHECK(c != NULL);
		CHECK(vpd_compat_find_v2132(vpd_compat_v2132_cmd32(x), 1) == x);
		if (x->flags & VPD_CV_SAME) {
			CHECK_EQ(x->size, c->size32);
			CHECK(vpd_compat_find_v2132(vpd_compat_v2132_cmd32(x), 0) == NULL);
		} else {
			CHECK(x->size + x->nbuf * 4u + (x->flags & VPD_CV_ENC ? 4u : 0u) <= c->size32);
			CHECK(vpd_compat_find(vpd_compat_v2132_cmd32(x)) == NULL);
		}
	}
	/* the numbers the NBD (v2.132) libhdal issues */
	CHECK(vpd_compat_find_v2132(0xc1b8550b, 0) != NULL);	/* TRIGGER_DECODE 440 */
	CHECK(vpd_compat_find_v2132(0xc160550a, 0) != NULL);	/* TRIGGER_VPE 352 */
	CHECK(vpd_compat_find_v2132(0xc160550c, 0) != NULL);	/* PUSH_LIST_VPE 352 */
	CHECK(vpd_compat_find_v2132(0xc2e85511, 0) != NULL);	/* TRIGGER_ADV_ENCODE 744 */
	CHECK(vpd_compat_find_v2132(0xc0f85616, 0) != NULL);	/* GET_VG_BUFFER 248 */
	CHECK(vpd_compat_find_v2132(0xc0f85617, 0) != NULL);	/* RELEASE_VG_BUFFER 248 */
	CHECK(vpd_compat_find_v2132(0xc0c05510, 1) != NULL);	/* TRIGGER_LCD, same number */
	CHECK(vpd_compat_find_v2132(0xc0c05510, 0) == NULL);

	/* a decode trigger: 440 bytes, six 60-byte buffers */
	for (i = 0; i < 440 / 4; i++)
		u[i] = 0x1000 + i;
	x = vpd_compat_find_v2132(0xc1b8550b, 0);
	c = vpd_compat_find_native(x->cmd);
	memset(b32, 0, sizeof(b32));
	vpd_usr_from_v2132(b32, c->size32, u, x->size, x->bufs, x->nbuf);
	memset(&dt, 0, sizeof(dt));
	vpd_seg_in(c->seg, b32, &dt);
	CHECK_EQ(dt.fd, 0x1000u);
	CHECK_EQ(dt.in_bs_buffer.addr_pa, 0x1002u);
	CHECK_EQ(dt.in_bs_buffer.size, 0x1004);
	CHECK_EQ(dt.in_bs_buffer.addr_pa2, 0x1005u);
	CHECK_EQ((unsigned int)dt.out_frame_buffer.ddr_id, 0x1000u + 64 / 4);
	CHECK_EQ(dt.out_frame_buffer.addr_pa, 0x1000u + 68 / 4);
	CHECK_EQ(dt.queue_handle, 0x1000u + 428 / 4);
	CHECK_EQ(dt.p_user_data, 0x1000u + 432 / 4);

	/* the encoder trigger: 744 bytes, no force_keyframe; the result at 728 */
	for (i = 0; i < 744 / 4; i++)
		u[i] = 0x2000 + i;
	x = vpd_compat_find_v2132(0xc2e85511, 0);
	c = vpd_compat_find_native(x->cmd);
	CHECK(x->flags & VPD_CV_ENC);
	vpd_enc_from_v2132(b32, u);
	memset(&et, 0, sizeof(et));
	vpd_seg_in(c->seg, b32, &et);
	CHECK_EQ(et.fd, 0x2000u);
	CHECK_EQ(et.max_out_bs_buffer.addr_pa, 0x2000u + 68 / 4);
	CHECK_EQ(et.enc_type, 0x2000u + 248 / 4);
	CHECK_EQ(et.force_keyframe, 0u);
	CHECK_EQ(et.h26x.ver, 0x2000u + 260 / 4);
	CHECK_EQ(et.queue_handle, 0x2000u + 736 / 4);
	CHECK_EQ(et.p_user_data, 0x2000u + 740 / 4);
	et.out_bs_length = 4321;
	vpd_seg_out(c->seg, &et, b32);
	CHECK_EQ(get32c(b32, VPD32_ENC_OUT), 4321u);	/* what goes back to +728 */

	/* a VG buffer: 248 bytes, the buffer at 12 */
	memset(raw, 0, sizeof(raw));
	cput32(raw, 4, 3);				/* line_idx */
	cput32(raw, 16, 0x19000000);			/* addr_pa (ddr_id at 12) */
	cput32(raw, 72, 0x10);				/* frame_info.type, 60 bytes on */
	cput32(raw, 240, 1);				/* post_handling (v2.133: 244) */
	x = vpd_compat_find_v2132(0xc0f85616, 0);
	c = vpd_compat_find_native(x->cmd);
	memset(b32, 0, sizeof(b32));
	vpd_usr_from_v2132(b32, c->size32, raw, x->size, x->bufs, x->nbuf);
	memset(&vg, 0, sizeof(vg));
	vpd_seg_in(c->seg, b32, &vg);
	CHECK_EQ(vg.buffer_info.addr_pa, 0x19000000u);
	CHECK_EQ(vg.frame_info.type, 0x10u);
	CHECK_EQ(vg.post_handling, 1u);
	vg.buffer_info.size = 0xbf400;
	vpd_seg_out(c->seg, &vg, b32);
	memset(o, 0, sizeof(o));
	vpd_usr_to_v2132(o, x->size, b32, c->size32, x->bufs, x->nbuf);
	CHECK_EQ(get32c(o, 16), 0x19000000u);
	CHECK_EQ(get32c(o, 24), 0xbf400u);		/* size: +12 into the buffer */
	CHECK_EQ(get32c(o, 72), 0x10u);

	/* a GET_COPY_MULTI_DOUT entry: 224 private bytes, the 232-byte dout */
	memset(raw, 0, sizeof(raw));
	cput32(raw, 224 + 0, 3);			/* channel_fd.line_idx */
	cput32(raw, 224 + 4, 0x10002);			/* channel_fd.id */
	cput32(raw, 224 + 188, 4096);			/* bs_buf_len */
	cput32(raw, 224 + 192, 0x7e000000);		/* bs_buf */
	memset(e, 0, sizeof(e));
	vpd_dout_from_v2132(e + 224, raw + 224);
	memset(&dout, 0, sizeof(dout));
	vpd_seg_in(vpd_seg_dout, e + 224, &dout);
	CHECK_EQ(dout.channel_fd.line_idx, 3);
	CHECK_EQ(dout.channel_fd.id, 0x10002);
	CHECK_EQ(dout.bs_buf_len, 4096u);
	CHECK_EQ(dout.bs_buf, 0x7e000000u);
	dout.bs.bs_len = 1000;
	dout.bs.codec = 1;
	dout.bs.timestamp = 0x123456789ull;
	dout.bs.qp_value = 26;
	dout.bs.motion_ratio = 7;
	dout.retval = -2;
	vpd_seg_out(vpd_seg_dout, &dout, e + 224);
	memset(o, 0, sizeof(o));
	vpd_dout_to_v2132(o + 224, e + 224);
	CHECK_EQ(get32c(o, 224 + 4), 0x10002u);
	CHECK_EQ(get32c(o, 224 + 20 + 12), 1000u);	/* k3: libhdal's +244 */
	CHECK_EQ(get32c(o, 224 + 20 + 20), 1u);		/* codec */
	CHECK_EQ(get32c(o, 224 + 20 + 40), 0x23456789u);	/* timestamp */
	CHECK_EQ(get32c(o, 224 + 20 + 37 * 4), 26u);	/* qp_value */
	CHECK_EQ(get32c(o, 224 + 20 + 39 * 4), 7u);	/* motion_ratio */
	CHECK_EQ(get32c(o, 224 + 188), 4096u);
	CHECK_EQ((int)get32c(o, 224 + 208), -2);	/* libhdal's +432 */

	/* the pull: channel_fd and timeout_ms in; out as the AArch32 build's pull_to_v2132 */
	memset(raw, 0, sizeof(raw));
	cput32(raw, 0, 2);				/* line_idx */
	cput32(raw, 4, 0x10001);			/* id */
	cput32(raw, 220, 500);				/* timeout_ms */
	memset(e, 0, sizeof(e));
	vpd_compat_pull_from_v2132(raw, e);
	vpd_compat_pull_in(e, &pl);
	CHECK_EQ(pl.channel_fd.line_idx, 2);
	CHECK_EQ(pl.channel_fd.id, 0x10001);
	CHECK_EQ(pl.timeout_ms, 500);
	memset(&dout.bs, 0, sizeof(dout.bs));
	dout.bs.bs_len = 777;
	dout.bs.codec = 2;
	dout.bs.qp_value = 30;
	memcpy(pl.bs, &dout.bs, sizeof(pl.bs));
	pl.ddr_id = 1;
	pl.bs_pa = 0x1a000000;
	pl.bs_len = 777;
	memset(&pl.dout, 0, sizeof(pl.dout));
	pl.dout.channel_fd = pl.channel_fd;
	pl.dout.bs = dout.bs;
	vpd_compat_pull_out(&pl, e);
	vpd_compat_pull_to_v2132(e, o);
	CHECK_EQ(get32c(o, 4), 0x10001u);
	CHECK_EQ(get32c(o, 48 + 12), 777u);		/* k3 */
	CHECK_EQ(get32c(o, 48 + 20), 2u);		/* codec */
	CHECK_EQ(get32c(o, 48 + 37 * 4), 30u);		/* qp_value */
	CHECK_EQ(get32c(o, 208), 1u);			/* ddr_id */
	CHECK_EQ(get32c(o, 212), 0x1a000000u);		/* bs_pa */
	CHECK_EQ(get32c(o, 216), 777u);			/* bs_len */
	CHECK_EQ(get32c(o, 220), 500u);			/* timeout_ms */
	CHECK_EQ(get32c(o, 224 + 4), 0x10001u);		/* the dout to release it with */
	CHECK_EQ(get32c(o, 224 + 20 + 12), 777u);
}
#endif

/*
 * VPD_SET/GET_HDAL_MODULE_INFO as libhdal uses it (both widths): SET cmd 1
 * with arg[0] add/remove at byte 4 and the pid at byte 16; GET's bit 0 of
 * byte 8 says a pid is registered, byte 0x30 is the share flag
 */
static unsigned int hget32(const unsigned char *b, unsigned int off)
{
	unsigned int v;

	memcpy(&v, b + off, 4);
	return v;
}

static void test_hdal_info(void)
{
	vpd_hdal_module_info_t rec, m;
	unsigned char b[80];

	memset(&rec, 0, sizeof(rec));
	memset(b, 0, sizeof(b));
	b[0] = VPD_HDAL_CMD_PID;
	b[4] = 1;
	b[16] = 0x34;
	b[17] = 0x12;			/* pid 0x1234 */
	memcpy(&m, b, sizeof(m));
	vpd_hdal_info_set(&rec, &m);
	memcpy(b, &rec, sizeof(b));
	CHECK_EQ(b[8] & 1, 1);
	CHECK_EQ(hget32(b, 12), 1);	/* count */
	CHECK_EQ(hget32(b, 16), 0x1234);	/* slot 0 */
	CHECK_EQ(hget32(b, 0x30), 0);
	/* the share flag */
	memset(&m, 0, sizeof(m));
	m.cmd = VPD_HDAL_CMD_FLAG;
	m.arg[0] = 7;
	vpd_hdal_info_set(&rec, &m);
	memcpy(b, &rec, sizeof(b));
	CHECK_EQ(hget32(b, 0x30), 1);
	CHECK_EQ(b[8] & 1, 1);
	/* removing the pid clears the bit; the flag stays */
	memset(&m, 0, sizeof(m));
	m.cmd = VPD_HDAL_CMD_PID;
	m.arg[3] = 0x1234;
	vpd_hdal_info_set(&rec, &m);
	memcpy(b, &rec, sizeof(b));
	CHECK_EQ(b[8] & 1, 0);
	CHECK_EQ(hget32(b, 12), 0);
	CHECK_EQ(hget32(b, 16), 0);
	CHECK_EQ(hget32(b, 0x30), 1);
}

/* VPD_CLEAR_BLK_BY_POOL as libhdal sends it: the DDR id, then the name */
static void test_clear_pool_blk(void)
{
	unsigned char b[36];
	vpd_clear_pool_blk_t c;

	memset(b, 0, sizeof(b));
	b[0] = 1;
	memcpy(b + 4, "vpe_ddr1", 9);
	memcpy(&c, b, sizeof(c));
	CHECK_EQ(c.ddr_id, 1);
	CHECK(!strcmp(c.pool_name, "vpe_ddr1"));
}

int main(void)
{
	test_clrwin();
#if !NVT_ABI_64
	test_usr_v2132();
	test_enc_v2132();
#endif
	test_em_sizes();
	test_dout();
	test_usr_codec();
	test_vgbuf();
	test_graph();
	test_fd_slots();
	test_em_cap();
	test_em_others();
	test_em_audio_disp();
	test_features();
	test_pools();
	test_notify();
	test_time();
	test_usr();
	test_au_info();
	test_din_builds();
	test_hdal_info();
	test_clear_pool_blk();
#if NVT_ABI_64
	test_compat();
	test_compat_v2132();
#endif
	TEST_DONE();
}
