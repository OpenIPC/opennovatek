// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_kflow_dei: the /dev/kflow_dei ABI (ioctl numbers and
 * structure sizes, as kflow_dei.ko's handlers copy them), em property
 * parsing, DIDN modes, stripes, IQ defaults, TMNR motion thresholds, the
 * engine configurations built for a job, and DI_IOC_GET_HW_SPEC_INFO.
 */
#include <stddef.h>
#include "host.h"
#include <nvt_abi.h>
#include "../kflow_dei/dei_flow_logic.h"
#include "../kdrv_dei/dei_eng_logic.h"

static void test_abi(void)
{
	CHECK_EQ(DI_IOC_GET_GMM_ENABLE, NVT_ABI(0xc0047864, 0xc0087864));
	CHECK_EQ(DI_IOC_SET_GMM_ENABLE, NVT_ABI(0x40047864, 0x40087864));
	CHECK_EQ(DI_IOC_GET_GMM_INFO, NVT_ABI(0xc0047865, 0xc0087865));
	CHECK_EQ(DI_IOC_SET_GMM_INFO, NVT_ABI(0x40047865, 0x40087865));
	CHECK_EQ(DI_IOC_GET_TMNR_ENABLE, NVT_ABI(0xc0047866, 0xc0087866));
	CHECK_EQ(DI_IOC_SET_TMNR_ENABLE, NVT_ABI(0x40047866, 0x40087866));
	CHECK_EQ(DI_IOC_GET_TMNR_INFO, NVT_ABI(0xc0047867, 0xc0087867));
	CHECK_EQ(DI_IOC_SET_TMNR_INFO, NVT_ABI(0x40047867, 0x40087867));
	CHECK_EQ(DI_IOC_GET_DIE_INFO, NVT_ABI(0xc0047868, 0xc0087868));
	CHECK_EQ(DI_IOC_SET_DIE_INFO, NVT_ABI(0x40047868, 0x40087868));
	CHECK_EQ(DI_IOC_SET_INIT, NVT_ABI(0x400478d9, 0x400878d9));
	CHECK_EQ(DI_IOC_SET_UNINIT, 0x78da);
	CHECK_EQ(DI_IOC_GET_HW_SPEC_INFO, 0xc02c78db);
	/* the sizes kflow_dei.ko copies */
	CHECK_EQ(sizeof(fd_di_en_info_t), 8);
	CHECK_EQ(sizeof(fd_di_gmm_param_t), 0x20);
	CHECK_EQ(sizeof(fd_di_tmnr_param_t), 0x1c);
	CHECK_EQ(sizeof(di_tmnr_param_t), 21);
	CHECK_EQ(sizeof(fd_di_die_param_t), 0x78);
	CHECK_EQ(sizeof(di_die_param_t), 0x74);
	CHECK_EQ(sizeof(di_die_init_info_t), 0x14);
	CHECK_EQ(sizeof(di_hw_info_t), 0x2c);
	CHECK_EQ(offsetof(di_hw_info_t, src), 0x0c);
	CHECK_EQ(offsetof(di_hw_info_t, dst), 0x1a);
	CHECK_EQ(offsetof(di_hw_info_t, src_valid), 0x28);
	CHECK_EQ(offsetof(di_hw_info_t, dst_valid), 0x29);
}

static struct video_property_t props[16];
static struct video_properties_t plist = { 16, props };

/* a src_w x src_h frame (both fields) deinterlaced into a frame of its size */
static void set_props(unsigned int src_w, unsigned int src_h, unsigned int dst_fmt,
		      unsigned int interlace, unsigned int didn)
{
	int n = 0;

	memset(props, 0, sizeof(props));
#define P(i, v) do { props[n].id = (i); props[n].value = (v); n++; } while (0)
	P(ID_SRC_FMT, 0x20);
	P(ID_SRC_BG_DIM, (src_w << 16) | src_h);
	P(ID_SRC_XY, 0);
	P(ID_SRC_DIM, (src_w << 16) | src_h);
	P(ID_DST_FMT, dst_fmt);
	P(ID_DST_BG_DIM, (src_w << 16) | src_h);
	P(ID_DST_XY, 0);
	P(ID_DST_DIM, (src_w << 16) | src_h);
	P(ID_FRAME_INTERLACE, interlace);
	P(DEI_ID_DIDN_MODE, didn);
#undef P
}

static void test_props(void)
{
	struct dei_vg_param p;

	set_props(720, 576, 0x10, 1, 0x31);
	CHECK_EQ(dei_parse_props(&plist, &p), 0);
	CHECK_EQ(dei_check_param(&p), 0);
	CHECK_EQ(p.src.bg_w, 720);
	CHECK_EQ(p.src.bg_h, 576);
	CHECK_EQ(p.dst.h, 576);
	CHECK_EQ(p.interlace, 1);
	CHECK_EQ(p.func, DEI_FUNC_TMNR | DEI_FUNC_TMDI | DEI_FUNC_SPDI);

	props[0].value = 0x10;		/* only YUV422 sources */
	CHECK_EQ(dei_parse_props(&plist, &p), DEI_PTY_ERR_SRC_FMT);
	set_props(720, 576, 0x30, 1, 0);
	CHECK_EQ(dei_parse_props(&plist, &p), DEI_PTY_ERR_DST_FMT);
	set_props(720, 576, 0x20, 1, 0);
	props[3].value = 720 << 16;	/* zero height */
	CHECK_EQ(dei_parse_props(&plist, &p), DEI_PTY_ERR_DIM);
	set_props(720, 576, 0x20, 3, 0);	/* interlace 3 parses, but no source type */
	CHECK_EQ(dei_parse_props(&plist, &p), 0);
	CHECK_EQ(dei_check_param(&p), DEI_PTY_ERR_SRC_FMT);
	set_props(4000, 576, 0x20, 1, 0);	/* 5 stripes */
	CHECK_EQ(dei_parse_props(&plist, &p), 0);
	CHECK_EQ(dei_check_param(&p), DEI_PTY_ERR_DIM);

	/* a field-height source into a frame-height destination: the engine
	 * does not scale, the bottom rows would stay unwritten */
	set_props(720, 576, 0x20, 1, 0);
	props[1].value = (720 << 16) | 288;	/* bg */
	props[3].value = (720 << 16) | 288;	/* window */
	CHECK_EQ(dei_parse_props(&plist, &p), 0);
	CHECK_EQ(dei_check_param(&p), DEI_PTY_ERR_DIM);

	/* TMNR references: kept only while the window, type and buffer stay */
	{
		struct dei_vg_param q2;
		unsigned long long k;

		set_props(720, 576, 0x20, 1, 0x31);
		dei_parse_props(&plist, &p);
		k = dei_ref_key(&p);
		q2 = p;
		CHECK_EQ(dei_ref_key(&q2), k);
		q2.src.bg_w = 960;		/* same window, wider stride */
		CHECK(dei_ref_key(&q2) != k);
		q2 = p;
		q2.src.bg_h = 592;
		CHECK(dei_ref_key(&q2) != k);
		q2 = p;
		q2.interlace = 0;		/* the other source type */
		CHECK(dei_ref_key(&q2) != k);
		q2 = p;
		q2.interlace = 2;		/* the same type */
		CHECK_EQ(dei_ref_key(&q2), k);
		q2 = p;
		q2.src.h = 560;
		CHECK(dei_ref_key(&q2) != k);
	}

	/* the list ends at the first id 0 */
	set_props(720, 576, 0x20, 1, 0);
	props[4].id = 0;
	CHECK_EQ(dei_parse_props(&plist, &p), 0);
	CHECK_EQ(p.dst_fmt, 0);
	CHECK_EQ(dei_check_param(&p), DEI_PTY_ERR_DST_FMT);

	/* DIDN: [3:0] denoise -> TMNR, [7:4] 0 none, 1 temporal, 2 spatial, 3+ both */
	CHECK_EQ(dei_didn_func(0x00), 0);
	CHECK_EQ(dei_didn_func(0x01), DEI_FUNC_TMNR);
	CHECK_EQ(dei_didn_func(0x10), DEI_FUNC_TMDI);
	CHECK_EQ(dei_didn_func(0x20), DEI_FUNC_SPDI);
	CHECK_EQ(dei_didn_func(0x33), DEI_FUNC_TMNR | DEI_FUNC_TMDI | DEI_FUNC_SPDI);
	CHECK_EQ(dei_didn_func(0xf0), DEI_FUNC_TMDI | DEI_FUNC_SPDI);

	CHECK_EQ(dei_src_type(0x20, 0), DEI_DRV_SRC_YUV422_PRO);
	CHECK_EQ(dei_src_type(0x20, 2), DEI_DRV_SRC_YUV422_INTER);
	CHECK_EQ(dei_dst_type(0x21), DEI_DRV_DST_YUV422_SCE);
	CHECK_EQ(dei_dst_type(0x11), DEI_DRV_DST_YUV420_SCE);
	CHECK_EQ(dei_dst_buf_size(720, 576, DEI_DRV_DST_YUV422), 720 * 576 * 2);
	CHECK_EQ(dei_dst_buf_size(720, 576, DEI_DRV_DST_YUV420), 720 * 576 * 3 / 2);
	CHECK_EQ(dei_dst_buf_size(720, 576, DEI_DRV_DST_YUV422_SCE), 576 * 23 * 0x30);
	CHECK_EQ(dei_dst_buf_size(720, 576, DEI_DRV_DST_YUV420_SCE), 576 * 35 * 0x30 / 2);
}

static void test_stripes(void)
{
	CHECK_EQ(dei_stripes(720), 1);
	CHECK_EQ(dei_stripes(960), 1);
	CHECK_EQ(dei_stripes(1920), 2);
	CHECK_EQ(dei_stripes(2000), 3);
	CHECK_EQ(dei_stripe_w(2000, 0), 960);
	CHECK_EQ(dei_stripe_w(2000, 2), 80);
	CHECK_EQ(dei_stripe_w(2000, 3), 0);
}

static void test_iq(void)
{
	struct dei_iq q;
	unsigned short th[9];

	dei_iq_default(&q);
	CHECK_EQ(q.gmm_en, 0);
	CHECK_EQ(q.tmnr_en, 0);
	CHECK_EQ(q.dif_en, 1);
	CHECK_EQ(q.gmm.gmm_alpha, 32);
	CHECK_EQ(q.gmm.gmm_prune, -8207);
	CHECK_EQ(q.tmnr.y_var, 20);
	CHECK_EQ(q.tmnr.motion_th_mult, 3);
	CHECK_EQ(q.tmnr.dpr_motion_th, 64);
	CHECK_EQ(q.die.mmb_scene_change_th, 1080);
	CHECK_EQ(q.die.ela_l_th, 20);
	CHECK_EQ(q.die.ch1_last_row_status_ctrl, 0);

	CHECK_EQ(dei_tmnr_on(0, DEI_FUNC_TMNR), 1);
	CHECK_EQ(dei_tmnr_on(0, 0), 0);
	CHECK_EQ(dei_tmnr_on(1, 0), 1);
	CHECK_EQ(dei_tmnr_on(2, DEI_FUNC_TMNR), 0);

	/* 720 wide: (720 - 100) % 128 = 108; 288 lines: 288 % 32 = 0 -> 32 */
	dei_tmnr_motion_th(th, 3, 720, 288);
	CHECK_EQ(th[0], 96);
	CHECK_EQ(th[1], 122);
	CHECK_EQ(th[2], 108 * 3 * 32 / 100);
	CHECK_EQ(th[3], 96);
	CHECK_EQ(th[6], 32 * 3);
	CHECK_EQ(th[7], 32 * 3 * 128 / 100);
	CHECK_EQ(th[8], 32 * 108 * 3 / 100);
	dei_tmnr_motion_th(th, 3, 228, 250);	/* (228-100)%128 = 0 -> 128; 250%32 = 26 */
	CHECK_EQ(th[2], 128 * 3 * 32 / 100);
	CHECK_EQ(th[6], 26 * 3);
}

static void test_build(void)
{
	struct dei_drv_job_cfg c;
	struct dei_vg_param p;
	struct dei_job_bufs b = { 0x09600000, { 0x09700000, 0 } };
	struct dei_ch_bufs cb = { 2, 0x0a000000, 0x0a002000, 0x0a002400, 0x0a100000 };
	struct dei_refs refs = { 0 };
	struct dei_regs r;
	struct dei_iq q;

	dei_iq_default(&q);
	set_props(1920, 1080, 0x10, 1, 0x20);	/* 1080i, spatial only */
	CHECK_EQ(dei_parse_props(&plist, &p), 0);
	dei_build_cfg(&c, &p, &b, &q, &cb, &refs, 0);
	CHECK_EQ(dei_prog_job(&r, &c), DEI_ERR_SRC_ALIGN);	/* 1080 lines: not 16-aligned */
	set_props(1920, 1088, 0x10, 1, 0x20);
	CHECK_EQ(dei_parse_props(&plist, &p), 0);
	CHECK_EQ(dei_check_param(&p), 0);
	/* buffers: a 1920x1088 interleaved 4:2:2 frame in, a 1920x1088 NV12 frame out */
	{
		unsigned int dsz[2] = { 1920 * 1088 * 3 / 2, 0 };

		CHECK(dei_bufs_check(&p, &b, 1920 * 1088 * 2, dsz) == NULL);
		CHECK(dei_bufs_check(&p, &b, 1920 * 1088 * 2 - 1, dsz) != NULL);
		dsz[0]--;
		CHECK(dei_bufs_check(&p, &b, 1920 * 1088 * 2, dsz) != NULL);
		dsz[0]++;
		b.dst_pa[0] = 0xfff00000u;
		CHECK(dei_bufs_check(&p, &b, 1920 * 1088 * 2, dsz) != NULL);
		b.dst_pa[0] = 0x09700000;
	}

	dei_build_cfg(&c, &p, &b, &q, &cb, &refs, 1);
	CHECK_EQ(c.src.fmt, DEI_DRV_SRC_YUV422_INTER);
	CHECK_EQ(c.src.addr[0], 0x09600000);
	CHECK_EQ(c.src.addr[1], 0x09600000 + 1920 * 2);	/* the next line */
	CHECK_EQ(c.src.x, 960);
	CHECK_EQ(c.src.w, 960);
	CHECK_EQ(c.src.bg_w, 1920);
	CHECK_EQ(c.src.bg_h, 1088);	/* the frame, as the engine reads it */
	CHECK_EQ(c.src.h, 1088);
	CHECK_EQ(c.dst.x, 960);
	CHECK_EQ(c.dst.w, 960);
	CHECK_EQ(c.dst.h, 1088);
	CHECK_EQ(c.dst.fmt, DEI_DRV_DST_YUV420);
	CHECK_EQ(c.ch_en[0], 1);
	CHECK_EQ(c.ch_en[1], 0);
	CHECK_EQ(c.tmnr.en, 0);
	CHECK_EQ(c.gmm.en, 0);
	CHECK_EQ(c.di.spdi_en, 1);
	CHECK_EQ(c.di.pmmb_en, 1);
	CHECK_EQ(c.di.pmmb_addr, 0x0a002400 + DEI_PMMB_BUF_SIZE);
	CHECK_EQ(c.di.md_th, 10);
	CHECK_EQ(dei_prog_job(&r, &c), 0);	/* the engine accepts it */

	/* progressive source: the bottom field follows the top one */
	set_props(720, 576, 0x20, 0, 0x01);
	CHECK_EQ(dei_parse_props(&plist, &p), 0);
	q.gmm_en = 1;
	dei_build_cfg(&c, &p, &b, &q, &cb, &refs, 0);
	CHECK_EQ(c.src.fmt, DEI_DRV_SRC_YUV422_PRO);
	/* the bottom field at bg_w * bg_h bytes: half of the 720x576 4:2:2 frame */
	CHECK_EQ(c.src.addr[1], 0x09600000 + 720 * 576);
	CHECK_EQ(c.tmnr.en, 1);
	CHECK_EQ(c.tmnr.rlt_w, 0);
	CHECK_EQ(c.ref_r.addr[0], c.src.addr[0]);	/* no reference yet: itself */
	CHECK_EQ(c.ref_w.addr[0], 0);
	CHECK_EQ(c.tmnr.var_addr, 0x0a000000);
	CHECK_EQ(c.tmnr.motion_addr, 0x0a002000);
	CHECK_EQ(c.tmnr.td_gmm_motion_th, 8);
	CHECK_EQ(c.gmm.en, 1);
	CHECK_EQ(c.gmm.buf_addr, 0x0a100000);
	CHECK_EQ(c.gmm.alpha_accuracy, 32 * 0x1fff);
	CHECK_EQ(dei_prog_job(&r, &c), 0);

	refs.cnt = 2;
	refs.addr[0][0] = 0x09400000;
	refs.addr[0][1] = 0x09410000;
	refs.addr[1][0] = 0x09200000;
	dei_build_cfg(&c, &p, &b, &q, &cb, &refs, 0);
	CHECK_EQ(c.tmnr.rlt_w, 1);
	CHECK_EQ(c.ref_r.addr[0], 0x09400000);
	CHECK_EQ(c.ref_r.addr[1], 0x09410000);
	CHECK_EQ(c.ref_w.addr[0], 0x09200000);

	/* no state buffers: no TMNR, GMM or PMMB, deinterlace still runs */
	memset(&cb, 0, sizeof(cb));
	dei_build_cfg(&c, &p, &b, &q, &cb, &refs, 0);
	CHECK_EQ(c.tmnr.en, 0);
	CHECK_EQ(c.gmm.en, 0);
	CHECK_EQ(c.di.pmmb_en, 0);
	CHECK_EQ(c.di.mmb_en, 1);
	CHECK_EQ(dei_prog_job(&r, &c), 0);
}

/*
 * The interlaced norms vcap316 knows (its norm table: 720x576I, 720x480I,
 * 960x576I, 960x480I; no 1080i): 576/480-line frames of 288/240-line
 * fields, 16-aligned, accepted with either source type. The heights stay
 * the frame's all the way to the engine (0x110/0x114: it reads h / 2 lines
 * of each field; a field height deinterlaces the top half only), and the
 * source buffer is one frame, w * h 4:2:2 pixels. A 1080-line frame is
 * refused, as the vendor's kflow_dei and kdrv_dei both do (no padding).
 */
static void test_norms(void)
{
	static const unsigned short norm[4][2] = {
		{ 720, 576 }, { 720, 480 }, { 960, 576 }, { 960, 480 },
	};
	struct dei_job_bufs b = { 0x09600000, { 0x09700000, 0 } };
	struct dei_ch_bufs cb = { 0 };
	struct dei_refs refs = { 0 };
	struct dei_drv_job_cfg c;
	struct dei_vg_param p;
	struct dei_regs r;
	struct dei_iq q;
	int i, il;

	dei_iq_default(&q);
	for (i = 0; i < 4; i++) {
		unsigned int w = norm[i][0], h = norm[i][1];
		unsigned int dsz[2] = { w * h * 3 / 2, 0 };

		for (il = 0; il <= 2; il++) {
			set_props(w, h, 0x10, il, 0x30);
			CHECK_EQ(dei_parse_props(&plist, &p), 0);
			CHECK_EQ(dei_check_param(&p), 0);
			CHECK_EQ(dei_stripes(p.src.w), 1);
			CHECK(dei_bufs_check(&p, &b, w * h * 2, dsz) == NULL);
			CHECK(dei_bufs_check(&p, &b, w * h * 2 - 1, dsz) != NULL);
			dei_build_cfg(&c, &p, &b, &q, &cb, &refs, 0);
			CHECK_EQ(c.src.addr[1] - c.src.addr[0], il ? w * 2 : w * h);
			memset(&r, 0, sizeof(r));
			CHECK_EQ(dei_prog_job(&r, &c), 0);
			CHECK_EQ(r.v[DEI_SRC_BG / 4], w | (h << 16));
			CHECK_EQ(r.v[DEI_SRC_WIN / 4], w | (h << 16));
			CHECK_EQ(r.v[DEI_DST_WIN / 4], w | (h << 16));
		}
	}
	set_props(1920, 1080, 0x10, 2, 0x20);
	CHECK_EQ(dei_parse_props(&plist, &p), 0);
	CHECK_EQ(dei_check_param(&p), 0);
	dei_build_cfg(&c, &p, &b, &q, &cb, &refs, 0);
	CHECK_EQ(dei_prog_job(&r, &c), DEI_ERR_SRC_ALIGN);
}

static void test_hw_info(void)
{
	di_hw_info_t h;

	memset(&h, 0, sizeof(h));
	h.feature = DI_FEATURE_INTER;
	h.src_fmt = 0x20;
	h.dst_fmt = 0x21;
	dei_hw_info(&h);
	CHECK_EQ(h.src_valid, 1);
	CHECK_EQ(h.dst_valid, 1);
	CHECK_EQ(h.src.min_w, 160);	/* raised to the destination's */
	CHECK_EQ(h.src.min_h, 32);
	CHECK_EQ(h.src.max_w, 960);
	CHECK_EQ(h.src.max_h, 4096);
	CHECK_EQ(h.dst.min_w, 160);
	CHECK_EQ(h.dst.min_h, 48);
	CHECK_EQ(h.dst.bg_w, 32);
	CHECK_EQ(h.dst.w, 32);

	memset(&h, 0, sizeof(h));
	h.src_fmt = 0x10;
	h.dst_fmt = 0x99;
	dei_hw_info(&h);
	CHECK_EQ(h.src_valid, 0);
	CHECK_EQ(h.dst_valid, 0);
}

int main(void)
{
	test_abi();
	test_props();
	test_stripes();
	test_iq();
	test_build();
	test_norms();
	test_hw_info();
	TEST_DONE();
}
