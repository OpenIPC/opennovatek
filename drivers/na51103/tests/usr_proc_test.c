// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_usr_proc: em job building and result parsing. */
#include "host.h"
#include "../usr_proc/usr_build.c"

static struct video_user_work_t work;

#define BUF(ddr, pa, va, sz) \
	{ .ddr_id = (ddr), .addr_pa = (pa), .addr_va = (va), .size = (sz) }

static void reset(void)
{
	memset(&work, 0, sizeof(work));
}

/* value of the input property called name, -1 if absent */
static long long prop(const char *name)
{
	int i;

	for (i = 0; i < MAX_PROCESS_PROPERTIES; i++)
		if (work.in_param[i].name[0] && !strcmp(work.in_param[i].name, name))
			return work.in_param[i].value;
	return -1;
}

static int nprops(void)
{
	int i = 0;

	while (i < MAX_PROCESS_PROPERTIES && work.in_param[i].name[0])
		i++;
	return i;
}

static void test_types(void)
{
	CHECK_EQ(usr_alloc_type(USR_ENTITY_TYPE_CAPTURE), 0x10);
	CHECK_EQ(usr_alloc_type(USR_ENTITY_TYPE_DISPLAY3), 0x63);
	CHECK_EQ(usr_alloc_type(USR_ENTITY_TYPE_IVS), 0x90);
	CHECK_EQ(usr_alloc_type(USR_ENTITY_TYPE_AUDIO_IN), 0x81);
	CHECK_EQ(usr_alloc_type(USR_ENTITY_TYPE_AUDIO_OUT), 0x80);
	CHECK_EQ(usr_alloc_type(0x32), 0);
	CHECK_EQ(usr_alloc_type(0), 0);

	CHECK(usr_buf_type_valid(0x10));
	CHECK(usr_buf_type_valid(0x15));
	CHECK(usr_buf_type_valid(0x16));
	CHECK(usr_buf_type_valid(0x34));
	CHECK(usr_buf_type_valid(0x90));
	CHECK(!usr_buf_type_valid(0x35));
	CHECK(!usr_buf_type_valid(0x17));
	CHECK(!usr_buf_type_valid(0));

	CHECK_EQ(usr_flip_rotate(0, 0), 0);
	CHECK_EQ(usr_flip_rotate(3, 2), 0x32);
	CHECK_EQ(usr_flip_rotate(4, 1), 0x01);
	CHECK_EQ(usr_flip_rotate(1, 7), 0x10);
	CHECK_EQ(usr_pack(1920, 1080), 0x07800438);
}

static void test_info_from_property(void)
{
	struct usr_property items[] = {
		{ 0x101, 0x10 }, { 0x205, 0x00100020 }, { 0x305, 0x02800168 },
		{ 0x400, 0x07800438 }, { 0x801, 25 }, { 0x50, 0 }, { 0x101, 0x20 },
	};
	struct usr_properties props = { 7, items };
	dim_t bg;
	rect_t r;
	vpd_buf_type_t t;
	int fr;

	usr_info_from_property(&props, &bg, &r, &t, &fr);
	CHECK_EQ(t, 0x10);		/* stops at id 0x50: 0x20 not taken */
	CHECK_EQ(r.x, 16);
	CHECK_EQ(r.y, 32);
	CHECK_EQ(r.w, 640);
	CHECK_EQ(r.h, 360);
	CHECK_EQ(bg.w, 1920);
	CHECK_EQ(bg.h, 1080);
	CHECK_EQ(fr, 25);

	items[0].value = 0x35;		/* invalid type -> 0 */
	usr_info_from_property(&props, NULL, NULL, &t, NULL);
	CHECK_EQ(t, 0);
}

static void test_clamp(void)
{
	rect_t r = { 0, 0, 0, 0 };

	CHECK_EQ(usr_clamp_src_rect(&r, 0, 1080), USR_CLAMP_BAD_BG);

	CHECK_EQ(usr_clamp_src_rect(&r, 1920, 1080), 0);	/* empty: whole frame */
	CHECK_EQ(r.w, 1920);
	CHECK_EQ(r.h, 1080);

	r = (rect_t){ 10, 20, 32, 16 };
	CHECK_EQ(usr_clamp_src_rect(&r, 1920, 1080), USR_CLAMP_MIN_W | USR_CLAMP_MIN_H);
	CHECK_EQ(r.x, 10);
	CHECK_EQ(r.w, 64);
	CHECK_EQ(r.h, 64);

	r = (rect_t){ 1000, 100, 1000, 100 };
	CHECK_EQ(usr_clamp_src_rect(&r, 1920, 1080), USR_CLAMP_OVER_W);
	CHECK_EQ(r.x, 0);
	CHECK_EQ(r.w, 1920);
	CHECK_EQ(r.y, 100);
	CHECK_EQ(r.h, 100);
}

static void test_props(void)
{
	struct usr_props b;
	unsigned int v;
	int i;

	reset();
	usr_props_init(&b, &work);
	usr_props_add(&b, "a_name_longer_than_21_chars", 7);
	CHECK_EQ(strlen(work.in_param[0].name), 21);
	CHECK_EQ(work.in_param[0].value, 7);
	for (i = 1; i < 40; i++)
		usr_props_add(&b, "x", i);
	CHECK_EQ(b.n, MAX_PROCESS_PROPERTIES);
	CHECK_EQ(b.overflow, 8);

	reset();
	work.out_param[0].id = 0x700;
	work.out_param[0].value = 1234;
	work.out_param[1].id = 0xc05;
	work.out_param[1].pch = 3;
	work.out_param[1].value = 99;
	work.out_param[3].id = 0x809;		/* after the id-0 end: not seen */
	CHECK_EQ(usr_prop_find(work.out_param, 0x700, &v), 0);
	CHECK_EQ(v, 1234);
	CHECK_EQ(usr_prop_find_ch(work.out_param, 0xc05, 3, &v), 0);
	CHECK_EQ(v, 99);
	CHECK_EQ(usr_prop_find_ch(work.out_param, 0xc05, 2, &v), -1);
	CHECK_EQ(usr_prop_find(work.out_param, 0x809, &v), -1);
}

static void test_capture(void)
{
	usr_buffer_info_t out = { .ddr_id = 1, .addr_pa = 0x10000001, .addr_va = 0xc0000010,
				  .size = 0x1000 };
	usr_param_cap_src_t src = { { 1920, 1080 }, { 0, 0, 1920, 1080 } };
	usr_param_cap_dst_t dst = { { 960, 544 }, { 0, 0, 960, 540 }, VPD_BUFTYPE_YUV420_SP,
				    VPD_FLIP_HORIZONTAL, 0, 0, 2 };

	reset();
	usr_build_capture(&work, 0x10000005, &out, &src, &dst);
	CHECK_EQ(work.type, 0x10);
	CHECK_EQ(work.fd, 0x10000005);
	CHECK_EQ(work.engine, 0xffffffff);
	CHECK_EQ(work.minor, 0xffffffff);
	CHECK_EQ(work.in_addr_pa, 0x10000020);
	CHECK_EQ(work.out_addr_va, 0xc0000020);
	CHECK_EQ(work.out_size, 0x1000);
	CHECK_EQ(work.out_ddr_id, 1);
	CHECK(!strcmp(work.in_param[0].name, "src_bg_dim"));
	CHECK_EQ(prop("src_bg_dim"), 0x07800438);
	CHECK_EQ(prop("dst_bg_dim"), 0x03c00220);
	CHECK_EQ(prop("dst_dim"), 0x03c0021c);
	CHECK_EQ(prop("dst_fmt"), 0x10);
	CHECK_EQ(prop("buf_size"), 0x1000);
	CHECK_EQ(prop("cap_feature"), 0x100 | 2 << 5);
	CHECK_EQ(prop("flip_rotate"), 0x20);
	CHECK_EQ(nprops(), 12);
	CHECK_EQ(work.in_param[12].name[0], 0);	/* end marker */

	reset();
	dst.ext_manual_h = 8;
	dst.flip_mode = VPD_FLIP_NONE;
	dst.cap_method = 3;
	usr_build_capture(&work, 0x10000005, &out, &src, &dst);
	CHECK_EQ(prop("cap_feature"), 0x1a100100);
	CHECK_EQ(prop("flip_rotate"), -1);
	CHECK_EQ(prop("cap_extend_h"), 8);
}

static void test_vpe(void)
{
	usr_buffer_info_t in = BUF(0, 0x2000000, 0xd0000000, 0x5eec00);
	usr_buffer_info_t out = BUF(0, 0x3000000, 0xd1000000, 0x100000);
	usr_video_frame_info_t ii = { .type = VPD_BUFTYPE_YUV420_SP, .dim = { 1920, 1080 } };
	usr_video_frame_info_t oi = { .type = VPD_BUFTYPE_YUV422, .dim = { 704, 576 } };
	usr_param_vpe_t p = {
		.priority = 3,
		.src_rect = { 0, 0, 0, 0 },
		.dst_rect = { 0, 0, 704, 576 },
		.flip_mode = VPD_FLIP_VERTICAL, .rotate_mode = VPD_ROTATE_RIGHT,
		.di_mode = VPD_DI_SPATIAL, .dn_mode = VPD_DN_TEMPORAL,
		.shrp_mode = VPD_SHARPNESS_ON, .false_color = 2,
		.feature = VPD_VPE_PIP_LAYER,
		.p_in_frame_buffer = &in, .p_out_frame_buffer = &out,
		.p_in_frame_info = &ii, .p_out_frame_info = &oi,
		.uv_swap = 0, .sub_ratio_thld = 77, .side_info_ofs = 0x40, .side_info_size = 0x80,
	};

	reset();
	CHECK_EQ(usr_build_vpe(&work, 0x40000102, &p), 0);
	CHECK_EQ(work.type, 0x40);
	CHECK_EQ(work.priority, 3);
	CHECK_EQ(work.in_addr_pa, 0x2000000);
	CHECK_EQ(work.out_addr_pa, 0x3000000);
	CHECK_EQ(p.src_rect.w, 1920);		/* clamped in place */
	CHECK_EQ(prop("src_dim"), 0x07800438);
	CHECK_EQ(prop("src_type"), 2);
	CHECK_EQ(prop("dst_bg_dim"), 0x02c00240);
	CHECK_EQ(prop("dst_fmt"), 0x20);
	CHECK_EQ(prop("flip_rotate"), 0x12);
	CHECK_EQ(prop("vpe_feature"), 0x2000001);
	CHECK_EQ(prop("didn_mode"), 0x2121);
	CHECK_EQ(prop("sub_ratio_thld"), 0x2121);
	CHECK_EQ(prop("side_info_size"), 0x80);
	CHECK_EQ(prop("src_xy2"), -1);

	reset();
	p.pip_src_rect = (rect_t){ 8, 8, 320, 240 };
	p.uv_swap = 1;
	usr_build_vpe(&work, 0x40000102, &p);
	CHECK_EQ(prop("src_dim2"), 0x014000f0);
	CHECK_EQ(prop("src_type"), 0);
	/* the AArch64 build (and this LP64 host) sends vpe_slice too */
	CHECK_EQ(nprops(), NVT_ABI(21, 22));
#if NVT_ABI_64
	CHECK_EQ(prop("vpe_slice"), 0);
#endif
}

static void test_h26x(void)
{
	usr_buffer_info_t in = BUF(0, 0x2000000, 0, 0x1000);
	usr_buffer_info_t out = BUF(0, 0x3000010, 0x3000010, 0x2000);
	usr_buffer_info_t ref = BUF(0, 0x4000000, 0xc4000000, 0x3000);
	VG_H26XENC_FEATURE feat = { .gop_num = 50, .profile = 100 };
	VG_H26XENC_LPM lpm = { 2 };
	usr_video_adv_h26xenc_param_t p = {
		.in_frame_info = { .type = VPD_BUFTYPE_YUV420_SCE, .dim = { 1280, 720 },
				   .timestamp = 0x123456789ULL },
		.enc_type = VPUSR_ENC_TYPE_H265, .slice_type = VPUSR_SLICE_TYPE_I,
		.params = { .p_enc_feature = &feat, .p_lpm = &lpm },
		.param_ver = 5,
	};
	h26x_param_set set;

	reset();
	memset(&set, 0, sizeof(set));
	usr_build_h26x_enc(&work, &set, 0x31000007, &in, &out, &ref, &p);
	CHECK_EQ(work.type, 0x31);
	CHECK_EQ(work.out_addr_pa, 0x3000020);
	CHECK_EQ(work.bypass_timestamp, 0x123456789ULL);
	CHECK(work.extra_in_data.p_data == &set);
	CHECK_EQ(work.extra_in_data.data_size, sizeof(set));
	CHECK_EQ(prop("src_fmt"), 0x11);
	CHECK_EQ(prop("slice_type"), 2);
	CHECK_EQ(prop("ref_frame_addr_va"), 0xc4000000);
#if NVT_ABI_64
	CHECK_EQ(prop("h26x_param_addr_l"), 0);
	CHECK_EQ(prop("h26x_param_addr_h"), 0);
#else
	CHECK_EQ(prop("h26x_param_addr"), 0);
#endif
	CHECK_EQ(set.ver, 0x20200120);
	CHECK_EQ(set.codec_type, VG_CODEC_TYPE_H265);
	CHECK_EQ(set.update_mask, H26X_UPD_FEATURE | H26X_UPD_LPM);
	CHECK_EQ(set.enc_feature.gop_num, 50);
	CHECK_EQ(set.lpm.enable, 2);
	CHECK_EQ(set.param_ver, 5);

	reset();
	p.slice_type = VPUSR_SLICE_TYPE_AUTO;
	p.enc_type = VPUSR_ENC_TYPE_H264;
	ref.addr_va = 0;
	usr_build_h26x_enc(&work, &set, 0x31000007, &in, &out, &ref, &p);
	CHECK_EQ(prop("slice_type"), -1);
	CHECK_EQ(prop("ref_frame_addr_pa"), -1);
	CHECK_EQ(set.codec_type, VG_CODEC_TYPE_H264);
}

static void test_jpeg(void)
{
	usr_buffer_info_t in = BUF(0, 0x2000000, 0, 0x1000), out = BUF(0, 0x3000000, 0, 0x2000);
	usr_video_jpeg_encode_param_t p = {
		.in_frame_info = { .type = VPD_BUFTYPE_YUV420_SP, .dim = { 1920, 1088 } },
		.src_framerate = 30,
		.fps_ratio = { .numerator = 1, .denominator = 2 },
		.jpeg = { .image_quality = 70, .src_dim = { 1920, 1080 }, .rotate = 3,
			  .bitrate = 4096, .vbr_mode = 1, .max_qp_value = 51 },
	};

	reset();
	usr_build_jpeg_enc(&work, 0x33000001, &in, &out, &p);
	CHECK_EQ(work.type, 0x33);
	CHECK_EQ(prop("src_dim"), 0x07800438);
	CHECK_EQ(prop("src_bg_dim"), 0x07800440);
	CHECK_EQ(prop("fps_ratio"), 0x00020001);
	CHECK_EQ(prop("flip_rotate"), 3);
	CHECK_EQ(prop("image_quality"), 70);
	CHECK_EQ(prop("jpeg_vbr_mode"), 1);
	CHECK_EQ(prop("max_qp_value"), 51);
}

static void test_decode(void)
{
	usr_buffer_info_t bs = BUF(0, 0x2000000, 0, 0x40000);
	usr_buffer_info_t out = { .ddr_id = 1, .addr_pa = 0x3000000, .size = 0x300000,
				  .addr_pa2 = 0x3400000, .addr_va2 = 0xd3400000, .size2 = 0xc0000 };
	usr_buffer_info_t sps = BUF(0, 0x5000000, 0, 64);
	usr_video_frame_info_t info = { .type = 0x10, .dim = { 1920, 1088 }, .poc_info = 4,
					.src_fmt = 0x90, .max_ref_num = 2, .dec_out_mode = 1 };

	reset();
	CHECK_EQ(usr_build_decode(&work, 0x20300001, &bs, &out, NULL, NULL, &sps, NULL, &info), 0);
	CHECK_EQ(work.type, 0x20);
	CHECK_EQ(work.chip, 3);
	CHECK_EQ(work.out_ddr_id2, 1);
	CHECK_EQ(work.out_addr_pa2, 0x3400000);
	CHECK_EQ(work.out_size2, 0xc0000);
	CHECK_EQ(prop("bitstream_size"), 0x40000);
	CHECK_EQ(prop("sub_yuv"), 2);
	CHECK_EQ(prop("sps_buf_size"), 64);
	CHECK_EQ(prop("vps_buf_addr_pa"), -1);
	CHECK_EQ(prop("yuv_width_threshold"), 1);

	reset();
	out.addr_pa2 = 0x3400004;
	bs.addr_pa = 0x2000010;
	CHECK_EQ(usr_build_decode(&work, 0x20000001, &bs, &out, NULL, NULL, NULL, NULL, &info), 5);
}

static void test_audio(void)
{
	usr_buffer_info_t buf = BUF(0, 0x2000000, 0, 3 * 640);
	usr_au_grab_param_t g = { .channel_bmp = 0x0b, .sample_rate = 8000, .bit_width = 16,
				  .mode = 1, .frame_samples = 320 };
	usr_au_render_param_t r = { .channel_bmp = 1, .sample_rate = 8000, .bit_width = 16,
				    .mode = 1, .codec_type = 4 };

	reset();
	CHECK_EQ(usr_build_au_grab(&work, 0x81000000, &buf, &g), 0);
	CHECK_EQ(work.type, 0x81);
	CHECK_EQ(work.out_size, 3 * 640);
	CHECK(!strcmp(work.in_param[8].name, "au_enc_type"));
	CHECK_EQ(work.in_param[8].pch, 3);
	CHECK_EQ(work.in_param[8].value, 3 << 16 | 1);
	CHECK_EQ(work.in_param[9].value, 32000);
	CHECK_EQ(work.in_param[10].value, 1280);	/* offset of the third channel */
	CHECK_EQ(work.in_param[11].value, 640);
	CHECK_EQ(prop("au_frame_samples"), 320);

	reset();
	buf.size = 1000;
	CHECK_EQ(usr_build_au_grab(&work, 0x81000000, &buf, &g), -1);
	reset();
	buf.size = 0x100000;
	g.channel_bmp = 0x7f;
	CHECK_EQ(usr_build_au_grab(&work, 0x81000000, &buf, &g), -2);
	reset();
	g.channel_bmp = 0x3f;
	CHECK_EQ(usr_build_au_grab(&work, 0x81000000, &buf, &g), 0);

	/* 2 x 0x80000000 bytes wraps a 32-bit sum to 0 */
	reset();
	g.channel_bmp = 0x03;
	g.bit_width = 32;
	g.frame_samples = 0x20000000;
	CHECK_EQ(usr_build_au_grab(&work, 0x81000000, &buf, &g), -1);
	/* a product that does not fit 32 bits */
	reset();
	g.frame_samples = 0x40000001;
	CHECK_EQ(usr_build_au_grab(&work, 0x81000000, &buf, &g), -1);
	/* a negative buffer size is no size */
	reset();
	g.bit_width = 16;
	g.frame_samples = 320;
	buf.size = -1;
	CHECK_EQ(usr_build_au_grab(&work, 0x81000000, &buf, &g), -1);
	/* exactly full */
	reset();
	g.channel_bmp = 0x0b;
	buf.size = 3 * 640;
	CHECK_EQ(usr_build_au_grab(&work, 0x81000000, &buf, &g), 0);
	buf.size = 0x100000;
	g.channel_bmp = 0x3f;

	reset();
	usr_build_au_render(&work, 0x80000000, &buf, &r);
	CHECK_EQ(work.type, 0x80);
	CHECK_EQ(prop("au_enc_type"), 4);
	CHECK_EQ(prop("au_block_size"), 0x400);
	CHECK_EQ(prop("au_resample_ratio"), 100);
	CHECK_EQ(prop("bitstream_size"), 0x100000);
}

static void test_osg_lcd_ivs(void)
{
	usr_buffer_info_t in = BUF(2, 0x2000004, 0xd0000004, 0x1000);
	usr_video_frame_info_t info = { .type = VPD_BUFTYPE_YUV422, .dim = { 720, 576 } };
	usr_osg_param_t o = { 6 };
	usr_lcd_param_t l = { .src_fps = 60, .src_dim = { 1280, 720 }, .src_bg_dim = { 1920, 1080 },
			      .disp1_xy = 0x10, .feature = 1 };

	reset();
	usr_build_osg(&work, 0x41000000, &in, &info, &o);
	CHECK_EQ(work.type, 0x41);
	CHECK_EQ(prop("osg_param_1"), 2);
	CHECK_EQ(work.out_addr_pa, 0x2000004);
	CHECK_EQ(nprops(), 3);

	reset();
	usr_build_lcd(&work, 0x61000000, &in, &info, &l);
	CHECK_EQ(work.type, 0x61);
	CHECK_EQ(work.in_addr_pa, 0x2000020);
	CHECK_EQ(work.out_addr_pa, 0x2000020);
	CHECK_EQ(work.out_addr_va, 0);
	CHECK_EQ(prop("src_fmt"), 0x20);
	CHECK_EQ(prop("disp1_dim"), 0x050002d0);
	CHECK_EQ(prop("src_bg_dim"), 0x07800438);
	CHECK_EQ(prop("src_frame_rate"), 60);

	reset();
	usr_build_ivs(&work, 0x90000000, &in, &info);
	CHECK_EQ(work.type, 0x90);
	CHECK_EQ(work.out_addr_pa, 0);
	CHECK_EQ(nprops(), 2);
}

static void test_results(void)
{
	usr_enc_cb_info e;
	usr_dec_cb_info d;
	usr_cap_cb_info c;
	usr_au_grab_cb_info a;
	usr_rc_enc_out o;
	usr_video_frame_info_t fi = { 0 };

	reset();
	work.fd = 0x31000001;
	work.out_addr_pa = 0x3000000;
	work.out_ddr_id = 1;
	work.bypass_timestamp = 42;
	work.out_param[0] = (struct video_user_param_t){ .id = 0x700, .value = 5000 };
	work.out_param[1] = (struct video_user_param_t){ .id = 0x809, .value = 2 };
	work.out_param[2] = (struct video_user_param_t){ .id = 0x846, .value = 9 };
	work.out_param[3] = (struct video_user_param_t){ .id = 0x855, .value = 33 };
	work.out_param[4] = (struct video_user_param_t){ .id = 0x701, .value = 7 };
	usr_result_enc(&work, 0, &e);
	CHECK_EQ(e.bs_len, 5000);
	CHECK_EQ(e.bs_info, 7);
	CHECK_EQ(e.slice_type, 2);
	CHECK_EQ(e.skip_cu_num, 9);
	CHECK_EQ(e.motion_ratio, 33);
	CHECK_EQ(e.bs_ddr_id, 1);
	CHECK_EQ(e.timestamp, 42);
	CHECK_EQ(usr_result_enc_sync(&work, &o), 0);
	CHECK_EQ(o.out_bs_length, 5000);
	CHECK_EQ(o.slice_type, 2);
	work.out_param[1].id = 0x808;
	CHECK_EQ(usr_result_enc_sync(&work, &o), -2);

	reset();
	work.out_addr_pa2 = 0x3400000;
	work.out_param[0] = (struct video_user_param_t){ .id = 0x102, .value = 0x07800440 };
	work.out_param[1] = (struct video_user_param_t){ .id = 0x103, .value = 0x07800440 };
	work.out_param[2] = (struct video_user_param_t){ .id = 0x517, .value = 0x00010002 };
	work.out_param[3] = (struct video_user_param_t){ .id = 0x100, .value = 0x1110 };
	work.out_param[4] = (struct video_user_param_t){ .id = 0x510, .value = 6 };
	usr_result_dec(&work, -1, &d);
	CHECK_EQ(d.status, -1);
	CHECK_EQ(d.dim.w, 1920);
	CHECK_EQ(d.dim2.w, 960);
	CHECK_EQ(d.bg_dim2.h, 544);
	CHECK_EQ(d.buf_type, 0x10);
	CHECK_EQ(d.buf_type2, 0x11);
	CHECK_EQ(d.poc_info, 6);
	usr_result_dec_sync(&work, &fi);
	CHECK_EQ(fi.type, 0x1110);
	CHECK_EQ(fi.dim.h, 1088);

	reset();
	work.root_time = 0x100000005ULL;
	work.in_param[0] = (struct video_user_param_t){ .id = 0x102, .value = 0x02d00240 };
	work.in_param[1] = (struct video_user_param_t){ .id = 0x100, .value = 0x10 };
	usr_result_capture(&work, 0, &c);
	CHECK_EQ(c.timestamp, 5);
	CHECK_EQ(c.out_w, 720);
	CHECK_EQ(c.out_h, 576);
	CHECK_EQ(c.out_fmt, 0x10);

	reset();
	work.out_param[0] = (struct video_user_param_t){ .id = 0xc05, .pch = 1, .value = 640 };
	work.out_param[1] = (struct video_user_param_t){ .id = 0xc06, .pch = 1, .value = 640 };
	work.out_param[2] = (struct video_user_param_t){ .id = 0xc05, .pch = 2, .value = 1280 };
	usr_result_au_grab(&work, 0, &a);
	CHECK_EQ(a.ch[1].offset, 640);
	CHECK_EQ(a.ch[1].size, 640);
	CHECK_EQ(a.ch[2].offset, 0);		/* no length: not reported */
}

int main(void)
{
	test_types();
	test_info_from_property();
	test_clamp();
	test_props();
	test_capture();
	test_vpe();
	test_h26x();
	test_jpeg();
	test_decode();
	test_audio();
	test_osg_lcd_ivs();
	test_results();
	TEST_DONE();
}
