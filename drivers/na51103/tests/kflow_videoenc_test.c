// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_kflow_videoenc: job properties and parameter sets
 * into kdrv settings, kdrv results into em properties.
 */
#include "host.h"
#include <stddef.h>
#include "../kflow_videoenc/venc_map.c"
#include <kflow_videoenc/kflow_videoenc_h26x.h>
#include "../kflow_videoenc/venc_compat.h"
#include <nvt_abi.h>
#include <nvt_hdal_mem.h>

static void prop(struct video_property_t *p, unsigned int id, unsigned int v)
{
	p->id = id;
	p->pch = 0;
	p->value = v;
}

static h26x_param_set base_ps(unsigned int codec)
{
	h26x_param_set ps;
	struct venc_rc_cbr *cbr = (void *)&ps.rate_control.rc_param;

	memset(&ps, 0, sizeof(ps));
	ps.ver = VIDEOENC_PARAM_H_VER;
	ps.update_mask = 0x7ffff;
	ps.codec_type = codec;
	ps.enc_feature.gop_num = 60;
	ps.enc_feature.profile = 100;
	ps.enc_feature.level_idc = 41;
	ps.enc_feature.entropy_mode = 1;
	ps.rate_control.rc_mode = VENC_RC_CBR;
	cbr->c.bitrate = 2000000;
	cbr->c.frame_rate_base = 30000;
	cbr->c.frame_rate_incr = 1001;
	cbr->c.init_i_qp = 26;
	cbr->c.max_i_qp = 45;
	cbr->c.min_i_qp = 15;
	cbr->c.init_p_qp = 28;
	cbr->c.max_p_qp = 46;
	cbr->c.min_p_qp = 16;
	cbr->c.static_time = 3;
	cbr->c.ip_weight = -20;
	ps.param_ver = 1;
	return ps;
}

static void test_layout(void)
{
	/* offsets the vendor's kflow reads the parameter set at */
	CHECK_EQ(offsetof(h26x_param_set, enc_feature), 24);
	CHECK_EQ(offsetof(h26x_param_set, vui), 68);
	CHECK_EQ(offsetof(h26x_param_set, deblock), 88);
	/* the QP map's address is pointer-sized: 8 bytes more from usr_qp on in LP64 */
	CHECK_EQ(offsetof(h26x_param_set, usr_qp), NVT_ABI(172, 176));
	CHECK_EQ(offsetof(h26x_param_set, usr_qp.qp_map_addr), NVT_ABI(176, 184));
	CHECK_EQ(offsetof(h26x_param_set, slice_split), NVT_ABI(180, 192));
	CHECK_EQ(offsetof(h26x_param_set, gdr), NVT_ABI(188, 200));
	CHECK_EQ(offsetof(h26x_param_set, row_rc), NVT_ABI(360, 372));
	CHECK_EQ(offsetof(h26x_param_set, aq), NVT_ABI(372, 384));
	CHECK_EQ(offsetof(h26x_param_set, param_ver), NVT_ABI(464, 476));
	CHECK_EQ(sizeof(h26x_param_set), NVT_ABI(468, 480));
	/* /dev/videoenc: the vendor's ioctl numbers in this width */
	CHECK_EQ(H26X_ENC_IOC_SET_OSG_WIN, NVT_ABI(0x40306583u, 0x40486583u));
	CHECK_EQ(H26X_ENC_IOC_SET_BUFFER_INFO, NVT_ABI(0x4014658cu, 0x4018658cu));
	CHECK_EQ(H26X_ENC_IOC_SET_INFO_BUFFER_INFO, NVT_ABI(0x400c6596u, 0x40186596u));
	CHECK_EQ(offsetof(FD_H26XENC_OSG_WIN, st_osg_win.st_grap.pa_addr), NVT_ABI(0x14, 0x20));
	/* the AArch32 callers' layouts the AArch64 kernel's compat path converts */
	CHECK_EQ(sizeof(FD_H26XENC_OSG_WIN32), 0x30);
	CHECK_EQ(offsetof(FD_H26XENC_OSG_WIN32, st_osg_win.st_grap.pa_addr), 0x14);
	CHECK_EQ(offsetof(FD_H26XENC_OSG_WIN32, st_osg_win.st_disp), 0x1c);
	CHECK_EQ(sizeof(H26XENC_REF_BUFFER_INFO32), 0x14);
	CHECK_EQ(sizeof(H26XENC_INFO_BUFFER_INFO32), 0x0c);
	CHECK_EQ(H26X_ENC_IOC_SET_OSG_WIN32, 0x40306583u);
	CHECK_EQ(H26X_ENC_IOC_GET_BUFFER_INFO32, 0xc014658cu);
	CHECK_EQ(H26X_ENC_IOC_SET_INFO_BUFFER_INFO32, 0x400c6596u);
	CHECK_EQ(offsetof(h26x_param_set, rate_control) + 4 +
		 offsetof(struct venc_rc_common, init_i_qp), 108);
	CHECK_EQ(offsetof(h26x_param_set, rate_control) + 4 +
		 offsetof(struct venc_rc_common, static_time), 116);
	CHECK_EQ(offsetof(h26x_param_set, rate_control) + 4 +
		 offsetof(struct venc_rc_evbr, still_kp_qp), 152);
	CHECK_EQ(offsetof(h26x_param_set, rate_control) + 4 +
		 offsetof(struct venc_rc_cbr, max_frame_size), 148);
	CHECK_EQ(offsetof(h26x_param_set, rate_control) + 4 +
		 offsetof(struct venc_rc_fixqp, fix_i_qp), 104);
}

static void test_props_and_update(void)
{
	struct venc_h26x_cfg cfg;
	struct video_property_t p[8];
	h26x_param_set ps = base_ps(VG_CODEC_TYPE_H264), ps2;
	const char *why = NULL;

	memset(&cfg, 0, sizeof(cfg));
	memset(p, 0, sizeof(p));
	prop(&p[0], VENC_PROP_SRC_FMT, VENC_FMT_YUV420);
	prop(&p[1], VENC_PROP_SRC_DIM, 1920 << 16 | 1080);
	prop(&p[2], VENC_PROP_SRC_FRM_RATE, 25);
	prop(&p[3], VENC_PROP_H26X_PARAM, 0x1234);
	prop(&p[4], VENC_PROP_SLICE_TYPE, 2);
	prop(&p[5], 0x999, 7);		/* after the end mark: not read */
	venc_h26x_parse_props(&cfg, p, 8);
	CHECK_EQ(cfg.in.src_fmt, VENC_FMT_YUV420);
	CHECK_EQ(cfg.in.src_dim, 1920 << 16 | 1080);
	CHECK_EQ(cfg.in.src_frm_rate, 25);
	/* AArch64: an address without its high word (0x811) is not followed */
	CHECK_EQ(cfg.in.param_addr, NVT_ABI(0x1234, 0));
	CHECK_EQ(cfg.in.force_idr, 1);
	CHECK(cfg.changed & VENC_CHG_SRC);
#if NVT_ABI_64
	prop(&p[5], VENC_PROP_H26X_PARAM_HI, 0xffffff80);
	venc_h26x_parse_props(&cfg, p, 8);
	CHECK_EQ(cfg.in.param_addr, 0xffffff8000001234ul);
	prop(&p[5], 0, 0);
#endif

	CHECK_EQ(venc_h26x_check(&cfg, &ps, &why), 0);
	CHECK(venc_h26x_check(&cfg, NULL, &why) < 0);
	ps2 = ps;
	ps2.ver = 0x20190101;
	CHECK(venc_h26x_check(&cfg, &ps2, &why) < 0);
	CHECK(!strcmp(why, "parameter set version"));
	ps2 = ps;
	ps2.codec_type = VG_CODEC_TYPE_JPEG;
	CHECK(venc_h26x_check(&cfg, &ps2, &why) < 0);
	cfg.in.src_fmt = 0x20;
	CHECK(venc_h26x_check(&cfg, &ps, &why) < 0);
	CHECK(!strcmp(why, "source format"));
	cfg.in.src_fmt = VENC_FMT_YUV420_SCE;
	CHECK_EQ(venc_h26x_check(&cfg, &ps, &why), 0);
	cfg.in.src_fmt = VENC_FMT_YUV420;

	/* first: everything; line offsets from the size */
	CHECK_EQ(venc_h26x_update(&cfg, &ps), 0xffffffff);
	CHECK_EQ(cfg.y_lofs, 1920);
	CHECK_EQ(cfg.c_lofs, 1920);
	CHECK_EQ(cfg.c_ofs, 1920 * 1080);
	CHECK_EQ(cfg.changed, 0);
	/* the same version again: nothing */
	CHECK_EQ(venc_h26x_update(&cfg, &ps), 0);
	/* a new version with the same contents: nothing (as the vendor) */
	ps.param_ver = 2;
	CHECK_EQ(venc_h26x_update(&cfg, &ps), 0);
	/* a new version, rate changed: its update_mask */
	ps.param_ver = 3;
	ps.update_mask = H26X_UPD_RATE_CONTROL;
	((struct venc_rc_cbr *)&ps.rate_control.rc_param)->c.bitrate = 4000000;
	CHECK_EQ(venc_h26x_update(&cfg, &ps), H26X_UPD_RATE_CONTROL);
	/* the source frame rate changed: rate control again */
	prop(&p[2], VENC_PROP_SRC_FRM_RATE, 30);
	venc_h26x_parse_props(&cfg, p, 8);
	CHECK_EQ(venc_h26x_update(&cfg, &ps), H26X_UPD_RATE_CONTROL);
	/* the size changed: everything */
	prop(&p[1], VENC_PROP_SRC_DIM, 1280 << 16 | 720);
	venc_h26x_parse_props(&cfg, p, 8);
	CHECK_EQ(venc_h26x_update(&cfg, &ps), 0xffffffff);
	CHECK_EQ(cfg.c_ofs, 1280 * 720);
	/* given buffer layout */
	ps.param_ver = 4;
	ps.update_mask = H26X_UPD_ENC_BUF_PARAM;
	ps.enc_buf_param.source_y_line_offset = 1344;
	ps.enc_buf_param.source_c_line_offset = 1344;
	ps.enc_buf_param.source_chroma_offset = 1344 * 736;
	CHECK_EQ(venc_h26x_update(&cfg, &ps), H26X_UPD_ENC_BUF_PARAM);
	CHECK_EQ(cfg.y_lofs, 1344);
	CHECK_EQ(cfg.c_ofs, 1344 * 736);

	/*
	 * YUV420 SCE: enc_buf_param's offsets as given (Sofia's 960x1080:
	 * 720, chroma 720 lines down); left 0, HDAL's SCE buffer layout
	 */
	CHECK_EQ(venc_sce_lofs(960), 720);
	CHECK_EQ(venc_sce_lofs(704), 528);
	CHECK_EQ(venc_sce_lofs(352), 272);	/* 264, rounded up to 16 */
	CHECK_EQ(venc_sce_lofs(1920), 1440);
	prop(&p[0], VENC_PROP_SRC_FMT, VENC_FMT_YUV420_SCE);
	prop(&p[1], VENC_PROP_SRC_DIM, 960 << 16 | 1080);
	venc_h26x_parse_props(&cfg, p, 8);
	ps.param_ver = 5;
	ps.enc_buf_param.source_y_line_offset = 720;
	ps.enc_buf_param.source_c_line_offset = 720;
	ps.enc_buf_param.source_chroma_offset = 720 * 1080;
	CHECK_EQ(venc_h26x_update(&cfg, &ps), 0xffffffff);
	CHECK_EQ(cfg.y_lofs, 720);
	CHECK_EQ(cfg.c_lofs, 720);
	CHECK_EQ(cfg.c_ofs, 720 * 1080);
	memset(&ps.enc_buf_param, 0, sizeof(ps.enc_buf_param));
	prop(&p[1], VENC_PROP_SRC_DIM, 704 << 16 | 576);
	venc_h26x_parse_props(&cfg, p, 8);
	ps.param_ver = 6;
	CHECK_EQ(venc_h26x_update(&cfg, &ps), 0xffffffff);
	CHECK_EQ(cfg.y_lofs, 528);
	CHECK_EQ(cfg.c_lofs, 528);
	CHECK_EQ(cfg.c_ofs, 528 * 576);
}

static void test_init(void)
{
	struct venc_h26x_cfg cfg;
	KDRV_VDOENC_INIT init;
	h26x_param_set ps = base_ps(VG_CODEC_TYPE_H264);
	struct venc_rc_fixqp *fq = (void *)&ps.rate_control.rc_param;

	memset(&cfg, 0, sizeof(cfg));
	cfg.in.src_dim = 1920 << 16 | 1080;
	cfg.in.src_fmt = VENC_FMT_YUV420;
	venc_h26x_update(&cfg, &ps);
	CHECK_EQ(venc_h26x_init(&cfg, &init), 0);
	CHECK_EQ(init.codec_type, VDOENC_TYPE_H264);
	CHECK_EQ(init.width, 1920);
	CHECK_EQ(init.height, 1080);
	CHECK_EQ(init.frame_rate, 29970);	/* fps x 1000 */
	CHECK_EQ(init.byte_rate, 250000);	/* bytes */
	CHECK_EQ(init.gop, 60);
	CHECK_EQ(init.init_i_qp, 26);
	CHECK_EQ(init.min_i_qp, 15);
	CHECK_EQ(init.max_i_qp, 45);
	CHECK_EQ(init.init_p_qp, 28);
	CHECK_EQ(init.min_p_qp, 16);
	CHECK_EQ(init.max_p_qp, 46);
	CHECK_EQ(init.static_time, 3);
	CHECK_EQ(init.ip_weight, -20);
	CHECK_EQ(init.e_profile, KDRV_VDOENC_PROFILE_HIGH);
	CHECK_EQ(init.e_entropy, KDRV_VDOENC_CABAC);
	CHECK_EQ(init.level_idc, 41);
	CHECK_EQ(cfg.frame_rate, 29970);
	/* baseline: CAVLC whatever was asked */
	ps.enc_feature.profile = 66;
	ps.param_ver = 9;
	venc_h26x_update(&cfg, &ps);
	venc_h26x_init(&cfg, &init);
	CHECK_EQ(init.e_profile, KDRV_VDOENC_PROFILE_BASELINE);
	CHECK_EQ(init.e_entropy, KDRV_VDOENC_CAVLC);
	/* H.265: main, CABAC */
	ps = base_ps(VG_CODEC_TYPE_H265);
	ps.enc_feature.entropy_mode = 0;
	ps.param_ver = 10;
	venc_h26x_update(&cfg, &ps);
	venc_h26x_init(&cfg, &init);
	CHECK_EQ(init.codec_type, VDOENC_TYPE_H265);
	CHECK_EQ(init.e_profile, KDRV_VDOENC_PROFILE_MAIN);
	CHECK_EQ(init.e_entropy, KDRV_VDOENC_CABAC);
	/* fixed QP: the vendor's placeholder rate, QP 1..51 */
	ps.rate_control.rc_mode = VENC_RC_FIXQP;
	memset(&ps.rate_control.rc_param, 0, sizeof(ps.rate_control.rc_param));
	fq->frame_rate_base = 25;
	fq->frame_rate_incr = 1;
	fq->fix_i_qp = 30;
	fq->fix_p_qp = 33;
	ps.param_ver = 11;
	venc_h26x_update(&cfg, &ps);
	CHECK_EQ(venc_h26x_init(&cfg, &init), 0);
	CHECK_EQ(init.byte_rate, 0x40000);
	CHECK_EQ(init.frame_rate, 25000);
	CHECK_EQ(init.init_i_qp, 30);
	CHECK_EQ(init.init_p_qp, 33);
	CHECK_EQ(init.min_p_qp, 1);
	CHECK_EQ(init.max_p_qp, 51);
	/* no rate in the set: the source's */
	fq->frame_rate_base = 0;
	cfg.in.src_frm_rate = 15;
	ps.param_ver = 12;
	venc_h26x_update(&cfg, &ps);
	venc_h26x_init(&cfg, &init);
	CHECK_EQ(init.frame_rate, 15000);
	/* unknown mode */
	ps.rate_control.rc_mode = 9;
	ps.param_ver = 13;
	venc_h26x_update(&cfg, &ps);
	CHECK(venc_h26x_init(&cfg, &init) < 0);
}

static void test_rc(void)
{
	struct venc_h26x_cfg cfg;
	h26x_param_set ps = base_ps(VG_CODEC_TYPE_H264);
	struct venc_rc_evbr *e = (void *)&ps.rate_control.rc_param;
	struct venc_rc_vbr *v = (void *)&ps.rate_control.rc_param;
	union {
		KDRV_VDOENC_CBR cbr;
		KDRV_VDOENC_VBR vbr;
		KDRV_VDOENC_EVBR evbr;
		KDRV_VDOENC_FIXQP fixqp;
	} u;
	KDRV_VDOENC_SET_PARAM_ID id;

	memset(&cfg, 0, sizeof(cfg));
	cfg.in.src_dim = 640 << 16 | 480;
	cfg.gop = 60;
	venc_h26x_update(&cfg, &ps);
	CHECK_EQ(venc_h26x_rc(&cfg, &id, &u, sizeof(u)), 0);
	CHECK_EQ(id, VDOENC_SET_CBR);
	CHECK_EQ(u.cbr.byte_rate, 250000);
	CHECK_EQ(u.cbr.frame_rate, 29970);
	CHECK_EQ(u.cbr.gop, 60);
	CHECK_EQ(u.cbr.max_p_qp, 46);
	CHECK(venc_h26x_rc(&cfg, &id, &u, 4) < 0);

	ps.rate_control.rc_mode = VENC_RC_VBR;
	v->change_pos = 70;
	ps.param_ver = 2;
	venc_h26x_update(&cfg, &ps);
	CHECK_EQ(venc_h26x_rc(&cfg, &id, &u, sizeof(u)), 0);
	CHECK_EQ(id, VDOENC_SET_VBR);
	CHECK_EQ(u.vbr.change_pos, 70);
	CHECK_EQ(u.vbr.ip_weight, -20);

	ps.rate_control.rc_mode = VENC_RC_EVBR;
	e->key_p_period = 50;
	e->kp_weight = 10;
	e->still_frame_cnd = 100;
	e->motion_ratio_thd = 30;
	e->motion_aq_str = -6;
	e->still_i_qp = 28;
	e->still_p_qp = 36;
	e->still_kp_qp = 30;
	ps.param_ver = 3;
	venc_h26x_update(&cfg, &ps);
	CHECK_EQ(venc_h26x_rc(&cfg, &id, &u, sizeof(u)), 0);
	CHECK_EQ(id, VDOENC_SET_EVBR);
	CHECK_EQ(u.evbr.key_p_period, 50);
	CHECK_EQ(u.evbr.kp_weight, 10);
	CHECK_EQ(u.evbr.motion_aq_st, -6);
	CHECK_EQ(u.evbr.i_psnr_cnd, 28);
	CHECK_EQ(u.evbr.p_psnr_cnd, 36);
	CHECK_EQ(u.evbr.kp_psnr_cnd, 30);
	CHECK_EQ(u.evbr.still_frm_cnd, 100);

	ps.rate_control.rc_mode = 0;
	ps.param_ver = 4;
	venc_h26x_update(&cfg, &ps);
	CHECK(venc_h26x_rc(&cfg, &id, &u, sizeof(u)) < 0);
}

static void test_features(void)
{
	h26x_param_set ps = base_ps(VG_CODEC_TYPE_H265);
	KDRV_VDOENC_ROW_RC r;
	KDRV_VDOENC_AQ a;
	KDRV_VDOENC_ROI roi;

	ps.row_rc.enable = 1;
	ps.row_rc.p_qp_range = 4;
	ps.row_rc.max_p_qp = 50;
	venc_h26x_row_rc(&ps, &r);
	CHECK_EQ(r.enable, 1);
	CHECK_EQ(r.p_qp_range, 4);
	CHECK_EQ(r.max_p_qp, 50);
	ps.aq.enable = 1;
	ps.aq.i_str = 3;
	ps.aq.max_delta_qp = 6;
	ps.aq.min_delta_qp = (unsigned char)-6;
	ps.aq.thd_table[29] = -77;
	venc_h26x_aq(&ps, &a);
	CHECK_EQ(a.i_str, 3);
	CHECK_EQ(a.min_delta_qp, -6);
	CHECK_EQ(a.thd_table[29], -77);
	ps.roi.st_roi[9].enable = 1;
	ps.roi.st_roi[9].coord_x = 32;
	ps.roi.st_roi[9].height = 64;
	ps.roi.st_roi[9].qp = -3;
	ps.roi.st_roi[9].mode = 1;
	venc_h26x_roi(&ps, &roi);
	CHECK_EQ(roi.st_roi[9].enable, 1);
	CHECK_EQ(roi.st_roi[9].coord_X, 32);
	CHECK_EQ(roi.st_roi[9].height, 64);
	CHECK_EQ(roi.st_roi[9].qp, -3);
	CHECK_EQ(roi.st_roi[9].qp_mode, 1);
	CHECK_EQ(roi.st_roi[0].enable, 0);
}

static void test_frame_and_result(void)
{
	struct venc_h26x_cfg cfg;
	struct video_entity_job_t job;
	KDRV_VDOENC_PARAM p;
	KDRV_VDOENC_RESULT r;
	struct video_property_t out[32];
	unsigned int n;

	memset(&cfg, 0, sizeof(cfg));
	memset(&job, 0, sizeof(job));
	cfg.in.src_fmt = VENC_FMT_YUV420_SCE;
	cfg.y_lofs = 1920;
	cfg.c_lofs = 1920;
	cfg.c_ofs = 1920 * 1088;
	job.in_buf.buf[0].addr_pa = 0x8000000;
	job.in_buf.buf[0].ddr_id = 0;
	job.out_buf.buf[0].addr_pa = 0x9000000;
	job.out_buf.buf[0].size = 0x80000;
	venc_h26x_frame(&cfg, &job, &p);
	CHECK_EQ(p.y_addr, 0x8000000);
	CHECK_EQ(p.c_addr, 0x8000000 + 1920 * 1088);
	CHECK_EQ(p.y_line_offset, 1920);
	CHECK_EQ(p.bs_addr_pa, 0x9000000);
	CHECK_EQ(p.bs_size, 0x80000);
	CHECK_EQ(p.src_cmps_en, 1);

	memset(&r, 0, sizeof(r));
	r.status = KDRV_VDOENC_OK;
	r.slice_type = KDRV_VODENC_I_SLICE;
	r.bs_len = 12345;
	r.vps_offset = -1;
	r.sps_offset = 0;
	r.pps_offset = 20;
	r.bs_offset = 30;
	r.frame_qp = 27;
	r.motion_ratio = 5;
	memset(out, 0xff, sizeof(out));
	n = venc_h26x_result_props(&r, out, 32);
	CHECK_EQ(n, 26);
	CHECK_EQ(out[0].id, 0x809);
	CHECK_EQ(out[0].value, 2);
	CHECK_EQ(out[1].id, 0x700);
	CHECK_EQ(out[1].value, 12345);
	CHECK_EQ(out[2].id, 0x814);
	CHECK_EQ(out[2].value, 0xffffffff);
	CHECK_EQ(out[5].id, 0x815);
	CHECK_EQ(out[5].value, 30);
	CHECK_EQ(out[23].id, 0x853);
	CHECK_EQ(out[23].value, 27);
	CHECK_EQ(out[25].id, 0x855);
	CHECK_EQ(out[25].value, 5);
	CHECK_EQ(out[26].id, 0);
	/* key P, P; a failed picture has no stream */
	r.slice_type = KDRV_VODENC_KP_SLICE;
	venc_h26x_result_props(&r, out, 32);
	CHECK_EQ(out[0].value, 4);
	r.slice_type = KDRV_VODENC_P_SLICE;
	r.status = KDRV_VDOENC_FAIL;
	venc_h26x_result_props(&r, out, 32);
	CHECK_EQ(out[0].value, 0);
	CHECK_EQ(out[1].value, 0);
	/* a short list: truncated, still ended */
	memset(out, 0xff, sizeof(out));
	n = venc_h26x_result_props(&r, out, 4);
	CHECK_EQ(n, 3);
	CHECK_EQ(out[3].id, 0);
	CHECK_EQ(venc_h26x_result_props(&r, out, 0), 0);
}

static void test_jpeg(void)
{
	struct venc_jpeg_in in;
	struct video_property_t p[12];
	struct video_entity_job_t job;
	KDRV_VDOJPGE_PARAM kp;
	KDRV_VDOJPGE_RESULT r;
	struct video_property_t out[4];
	const char *why = NULL;

	memset(&in, 0, sizeof(in));
	memset(p, 0, sizeof(p));
	memset(&job, 0, sizeof(job));
	prop(&p[0], VENC_PROP_SRC_FMT, VENC_FMT_YUV420);
	prop(&p[1], VENC_PROP_SRC_DIM, 704 << 16 | 576);
	prop(&p[2], VENC_PROP_IMG_QUALITY, 80);
	prop(&p[9], VENC_PROP_SRC_BG_DIM, 720 << 16 | 576);
	prop(&p[10], VENC_PROP_QUALITY, 60);
	prop(&p[3], VENC_PROP_RESTART, 4);
	prop(&p[4], VENC_PROP_BITRATE, 1000000);
	prop(&p[5], VENC_PROP_MIN_QUALITY, 10);
	prop(&p[6], VENC_PROP_MAX_QUALITY, 90);
	prop(&p[7], VENC_PROP_FR_BASE, 1);
	prop(&p[8], VENC_PROP_FR_INCR, 1);
	venc_jpeg_parse_props(&in, p, 12);
	CHECK_EQ(in.rc.enable, 1);
	CHECK_EQ(in.rc.base_qp, 60);
	CHECK_EQ(in.rc.max_quality, 90);
	{
		KDRV_VDOJPGE_RC rc;

		venc_jpeg_rc(&in, &rc);
		CHECK_EQ(rc.enable, 1);
		CHECK_EQ(rc.bitrate, 1000000);
		CHECK_EQ(rc.base_qp, 60);
		CHECK_EQ(rc.vbr_mode, 0);
		in.rc.vbr_mode = 2;	/* fixed quality */
		prop(&p[11], VENC_PROP_VBR_MODE, 2);
		venc_jpeg_parse_props(&in, p, 12);
		venc_jpeg_rc(&in, &rc);
		CHECK_EQ(rc.enable, 0);
		prop(&p[11], VENC_PROP_VBR_MODE, 1);
		venc_jpeg_parse_props(&in, p, 12);
		venc_jpeg_rc(&in, &rc);
		CHECK_EQ(rc.enable, 1);
		CHECK_EQ(rc.vbr_mode, 1);
	}
	job.id = 77;
	job.in_buf.buf[0].addr_pa = 0x1000000;
	job.out_buf.buf[0].addr_pa = 0x2000000;
	job.out_buf.buf[0].addr_va = 0xc2000000;
	job.out_buf.buf[0].size = 0x40000;
	CHECK_EQ(venc_jpeg_param(&in, &job, &kp, &why), 0);
	CHECK_EQ(kp.job_id, 77);
	CHECK_EQ(kp.c_addr, 0x1000000 + 720 * 576);
	CHECK_EQ(kp.y_line_offset, 720);
	CHECK_EQ(kp.encode_width, 704);
	CHECK_EQ(kp.quality, 80);
	CHECK_EQ(kp.retstart_interval, 4);
	CHECK_EQ(kp.bs_addr_va, 0xc2000000);
	CHECK_EQ(kp.in_fmt, KDRV_JPEGYUV_FORMAT_420);
	in.quality = 0;
	venc_jpeg_param(&in, &job, &kp, &why);
	CHECK_EQ(kp.quality, 60);	/* qp_value without image_quality */
	in.qp_value = 0;
	venc_jpeg_param(&in, &job, &kp, &why);
	CHECK_EQ(kp.quality, 50);
	in.quality = 300;
	venc_jpeg_param(&in, &job, &kp, &why);
	CHECK_EQ(kp.quality, 100);
	in.src_fmt = 0x30;
	CHECK(venc_jpeg_param(&in, &job, &kp, &why) < 0);
	/* YUV420 MB: NA51103's kflow_videoenc.ko refuses it (NA51068's takes only it) */
	in.src_fmt = VENC_FMT_YUV420_MB;
	CHECK(venc_jpeg_param(&in, &job, &kp, &why) < 0);
	in.src_fmt = VENC_FMT_YUV420;

	r.status = KDRV_VDOJPGE_OK;
	r.job_id = 77;
	r.bs_len = 4321;
	CHECK_EQ(venc_jpeg_result_props(&r, out, 4), 3);
	CHECK_EQ(out[0].id, 0x700);	/* the stream size first */
	CHECK_EQ(out[0].value, 4321);
	CHECK_EQ(out[1].id, 0x701);
	CHECK_EQ(out[2].id, 0x809);
	CHECK_EQ(out[2].value, 2);
	CHECK_EQ(out[3].id, 0);
	r.status = KDRV_VDOJPGE_FAIL;
	venc_jpeg_result_props(&r, out, 4);
	CHECK_EQ(out[0].value, 0);
}

static void test_rc_tail(void)
{
	h26x_param_set ps = base_ps(VG_CODEC_TYPE_H264);
	struct venc_h26x_cfg cfg;
	struct venc_rc_cbr *cbr = (void *)&ps.rate_control.rc_param;
	struct venc_rc_vbr *vbr = (void *)&ps.rate_control.rc_param;
	struct venc_rc_evbr *e = (void *)&ps.rate_control.rc_param;
	union {
		KDRV_VDOENC_CBR cbr;
		KDRV_VDOENC_VBR vbr;
		KDRV_VDOENC_EVBR evbr;
	} u;
	KDRV_VDOENC_SET_PARAM_ID id;
	int clamped;

	/* offsets in the parameter set, as the vendor reads them */
	CHECK_EQ(92 + 4 + offsetof(struct venc_rc_cbr, key_p_period), 124);
	CHECK_EQ(92 + 4 + offsetof(struct venc_rc_vbr, max_frame_size), 152);
	CHECK_EQ(92 + 4 + offsetof(struct venc_rc_evbr, p2_weight), 156);
	CHECK_EQ(92 + 4 + offsetof(struct venc_rc_evbr, max_frame_size), 168);

	memset(&cfg, 0, sizeof(cfg));
	cfg.in.src_dim = 640 << 16 | 480;
	cbr->key_p_period = 25;
	cbr->kp_weight = 7;
	cbr->lt_weight = -3;
	cbr->motion_aq_str = -6;
	cbr->max_frame_size = 100000;
	venc_h26x_update(&cfg, &ps);
	CHECK_EQ(venc_h26x_rc(&cfg, &id, &u, sizeof(u)), 0);
	CHECK_EQ(u.cbr.key_p_period, 25);
	CHECK_EQ(u.cbr.kp_weight, 7);
	CHECK_EQ(u.cbr.lt_weight, -3);
	CHECK_EQ(u.cbr.motion_aq_st, -6);
	CHECK_EQ(u.cbr.max_frame_size, 100000);
	ps.rate_control.rc_mode = VENC_RC_VBR;
	memset(&ps.rate_control.rc_param, 0, sizeof(ps.rate_control.rc_param));
	vbr->change_pos = 40;
	vbr->p3_weight = 9;
	vbr->max_frame_size = 5000;
	ps.param_ver = 2;
	venc_h26x_update(&cfg, &ps);
	venc_h26x_rc(&cfg, &id, &u, sizeof(u));
	CHECK_EQ(u.vbr.change_pos, 40);
	CHECK_EQ(u.vbr.p3_weight, 9);
	CHECK_EQ(u.vbr.max_frame_size, 5000);
	ps.rate_control.rc_mode = VENC_RC_EVBR;
	memset(&ps.rate_control.rc_param, 0, sizeof(ps.rate_control.rc_param));
	e->p2_weight = 4;
	e->max_frame_size = 77777;
	ps.param_ver = 3;
	venc_h26x_update(&cfg, &ps);
	venc_h26x_rc(&cfg, &id, &u, sizeof(u));
	CHECK_EQ(u.evbr.p2_weight, 4);
	CHECK_EQ(u.evbr.max_frame_size, 77777);

	CHECK_EQ(venc_osg_alpha(0, &clamped), 0);
	CHECK_EQ(clamped, 0);
	CHECK_EQ(venc_osg_alpha(4, &clamped), 127);
	CHECK_EQ(venc_osg_alpha(6, &clamped), 191);
	CHECK_EQ(venc_osg_alpha(7, &clamped), 255);
	CHECK_EQ(venc_osg_alpha(9, &clamped), 255);
	CHECK_EQ(clamped, 1);
}

/*
 * The OSD picture H26X_ENC_IOC_SET_OSG_WIN names: the bytes the engine
 * reads, and whether they lie in an HDAL memory region (the kernel side
 * of libhdal's IN_STAMP_IMG check)
 */
static void test_osg_graph(void)
{
	/* 64x32 ARGB1555 at libhdal's line offset (two bytes a pixel) */
	CHECK_EQ(venc_osg_graph_bytes(0, 64, 32, 128), 4096);
	/* ARGB8888, a line offset shorter than the picture: the picture's width counts */
	CHECK_EQ(venc_osg_graph_bytes(1, 64, 32, 4), 64 * 4 * 32);
	/* a longer line offset counts */
	CHECK_EQ(venc_osg_graph_bytes(3, 10, 2, 256), 512);
	/* I1 / I2 / I4: bits a pixel, whole bytes a line */
	CHECK_EQ(venc_osg_graph_bytes(4, 9, 1, 0), 2);
	CHECK_EQ(venc_osg_graph_bytes(5, 9, 1, 0), 3);
	CHECK_EQ(venc_osg_graph_bytes(6, 9, 1, 0), 5);
	/* an unknown type: four bytes a pixel */
	CHECK_EQ(venc_osg_graph_bytes(9, 3, 1, 0), 12);
	/* the largest the engine takes, and no picture: 0 for none, nor one past its 13 bits */
	CHECK_EQ(venc_osg_graph_bytes(1, 8191, 8191, 0xffff), 0xffffull * 8191);
	CHECK_EQ(venc_osg_graph_bytes(0, 64, 0, 128), 0);
	CHECK_EQ(venc_osg_graph_bytes(0, 0, 32, 128), 0);
	CHECK_EQ(venc_osg_graph_bytes(1, 8192, 1, 0), 0);
	CHECK_EQ(venc_osg_graph_bytes(1, 1, 8192, 0), 0);
	/* sizes whose product would wrap 64 bits (and the engine would read narrowed) */
	CHECK_EQ(venc_osg_graph_bytes(1, 0xffffffffu, 0xffffffffu, 0xffff), 0);
	CHECK_EQ(venc_osg_graph_bytes(1, 0x2000 + 64, 0x2000 + 32, 128), 0);

	/* the region check: inside, at either end, past them, wrapped, empty */
	CHECK(nvt_hdal_range_in(0x65c9000, 0x19a37000, 0x10800000, 4096));
	CHECK(nvt_hdal_range_in(0x65c9000, 0x19a37000, 0x65c9000, 0x19a37000));
	CHECK(!nvt_hdal_range_in(0x65c9000, 0x19a37000, 0x65c8fff, 2));
	CHECK(!nvt_hdal_range_in(0x65c9000, 0x19a37000, 0x1ffff000, 0x1001));
	CHECK(!nvt_hdal_range_in(0x65c9000, 0x19a37000, 0x80008000, 4096));	/* the kernel's */
	CHECK(!nvt_hdal_range_in(0x65c9000, 0x19a37000, 0x10800000, ~0ull));
	CHECK(!nvt_hdal_range_in(0x65c9000, 0x19a37000, ~0ull - 16, 32));
	CHECK(!nvt_hdal_range_in(0x65c9000, 0x19a37000, 0x10800000, 0));
}

int main(void)
{
	test_osg_graph();
	test_rc_tail();
	test_layout();
	test_props_and_update();
	test_init();
	test_rc();
	test_features();
	test_frame_and_result();
	test_jpeg();
	TEST_DONE();
}
