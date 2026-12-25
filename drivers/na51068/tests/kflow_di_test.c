// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_kflow_di: em properties to DEI321 jobs, checked
 * against the lists the vendor's kflow_di.ko + dei321_drv.ko produced for
 * the same em jobs (di_selftest under qemu-bench's engine trace; the state
 * buffer addresses 0x168..0x174 are the module's own allocations and not
 * compared), the window checks, DIDN modes, the TMNR reference states,
 * motion thresholds and the hardware limits the vendor reports.
 */
#include "host.h"
#include <stddef.h>
#include "../kflow_di/di_logic.h"
#include "../dei321_drv/dei321_logic.h"

/* vendor: 960x480 frame (interlace 2), 4:2:0 out, DIDN 0x20, src 0x07000000 */
static const u32 vendor_960h[][2] = {
	{ 0x004, 0x0000010a },
	{ 0x008, 0x00000114 },
	{ 0x030, 0x00000000 },
	{ 0x034, 0x00000000 },
	{ 0x038, 0x00000000 },
	{ 0x03c, 0x00000000 },
	{ 0x040, 0x00000000 },
	{ 0x044, 0x00000000 },
	{ 0x048, 0x00000000 },
	{ 0x04c, 0x00000000 },
	{ 0x050, 0x00000000 },
	{ 0x054, 0x00000000 },
	{ 0x058, 0x00000000 },
	{ 0x070, 0x00000000 },
	{ 0x074, 0x00000000 },
	{ 0x078, 0x00000000 },
	{ 0x07c, 0x00000000 },
	{ 0x080, 0x00000000 },
	{ 0x084, 0x00000000 },
	{ 0x088, 0x00000000 },
	{ 0x08c, 0x00000000 },
	{ 0x0a0, 0x00000000 },
	{ 0x0a4, 0x000003ff },
	{ 0x0a8, 0x000a2828 },
	{ 0x0ac, 0x00000604 },
	{ 0x0b0, 0x00080410 },
	{ 0x0b4, 0x0000143c },
	{ 0x0b8, 0x04380004 },
	{ 0x0bc, 0x00000000 },
	{ 0x0c0, 0x00000000 },
	{ 0x0c4, 0x00000000 },
	{ 0x0c8, 0x00000000 },
	{ 0x110, 0x01e003c0 },
	{ 0x114, 0x01e003c0 },
	{ 0x118, 0x00000000 },
	{ 0x11c, 0x01e003c0 },
	{ 0x120, 0x01e003c0 },
	{ 0x124, 0x00000000 },
	{ 0x128, 0x01e003c0 },
	{ 0x12c, 0x01e003c0 },
	{ 0x130, 0x00000000 },
	{ 0x134, 0x01e003c0 },
	{ 0x138, 0x01e003c0 },
	{ 0x13c, 0x00000000 },
	{ 0x150, 0x07000000 },
	{ 0x154, 0x07000780 },
	{ 0x158, 0x00000000 },
	{ 0x15c, 0x00000000 },
	{ 0x160, 0x00000000 },
	{ 0x164, 0x00000000 },
	{ 0x168, 0x00000000 },
	{ 0x16c, 0x00000000 },
	{ 0x174, 0x00000000 },
	{ 0x178, 0x07800000 },
	{ 0x17c, 0x00000000 },
	{ 0x190, 0x00000000 },
};

/* vendor: 720x576 interleaved, TMNR + GMM on, the second frame (src 0x07100000) */
static const u32 vendor_tmnr2[][2] = {
	{ 0x004, 0x000001ef },
	{ 0x008, 0x00000015 },
	{ 0x030, 0x00000000 },
	{ 0x034, 0x00000000 },
	{ 0x038, 0x00000000 },
	{ 0x03c, 0x00000000 },
	{ 0x040, 0x00000000 },
	{ 0x044, 0x00000000 },
	{ 0x048, 0x00000000 },
	{ 0x04c, 0x7fe00020 },
	{ 0x050, 0x0000b907 },
	{ 0x054, 0x9003ffe0 },
	{ 0x058, 0x0003dff1 },
	{ 0x070, 0xc30c0c14 },
	{ 0x074, 0x05001840 },
	{ 0x078, 0x08100882 },
	{ 0x07c, 0x007a0060 },
	{ 0x080, 0x00600067 },
	{ 0x084, 0x0067007a },
	{ 0x088, 0x007a0060 },
	{ 0x08c, 0x01400067 },
	{ 0x0a0, 0x00000000 },
	{ 0x0a4, 0x000003ff },
	{ 0x0a8, 0x000a2828 },
	{ 0x0ac, 0x00000604 },
	{ 0x0b0, 0x00080410 },
	{ 0x0b4, 0x0000143c },
	{ 0x0b8, 0x04380004 },
	{ 0x0bc, 0x00000000 },
	{ 0x0c0, 0x00000000 },
	{ 0x0c4, 0x00000000 },
	{ 0x0c8, 0x00000000 },
	{ 0x110, 0x024002d0 },
	{ 0x114, 0x024002d0 },
	{ 0x118, 0x00000000 },
	{ 0x11c, 0x024002d0 },
	{ 0x120, 0x024002d0 },
	{ 0x124, 0x00000000 },
	{ 0x128, 0x024002d0 },
	{ 0x12c, 0x024002d0 },
	{ 0x130, 0x00000000 },
	{ 0x134, 0x024002d0 },
	{ 0x138, 0x024002d0 },
	{ 0x13c, 0x00000000 },
	{ 0x150, 0x07100000 },
	{ 0x154, 0x071005a0 },
	{ 0x158, 0x07100000 },
	{ 0x15c, 0x071005a0 },
	{ 0x160, 0x07000000 },
	{ 0x164, 0x070005a0 },
	{ 0x178, 0x07800000 },
	{ 0x17c, 0x00000000 },
	{ 0x190, 0x00000000 },
};

static void props(struct video_property_t *pp, struct video_properties_t *ps, unsigned int w,
		  unsigned int h, unsigned int interlace, unsigned int dst_fmt, unsigned int didn)
{
	int n = 0;

#define P(i, v) do { pp[n].id = (i); pp[n].value = (v); n++; } while (0)
	P(ID_SRC_FMT, 0x20);
	P(ID_SRC_BG_DIM, (w << 16) | h);
	P(ID_SRC_XY, 0);
	P(ID_SRC_DIM, (w << 16) | h);
	P(ID_DST_FMT, dst_fmt);
	P(ID_DST_XY, 0);
	P(ID_DST_BG_DIM, (w << 16) | h);
	P(ID_DST_DIM, (w << 16) | h);
	P(ID_FRAME_INTERLACE, interlace);
	P(0x703, didn);
#undef P
	pp[n].id = 0;
	ps->max_p_num = 16;
	ps->p = pp;
}

static void compare(const struct dei321_config_s *c0, const u32 (*want)[2], unsigned int n)
{
	struct dei321_config_s c = *c0;
	u32 cmd[DEI321_JOB_CMDS * 2];
	unsigned int k, i, m;

	dei321_set_formats(&c);
	m = dei321_job_cmds(&c, cmd);
	for (k = 0; k < n; k++) {
		for (i = 0; i < m; i += 2)
			if ((cmd[i + 1] & 0xfff) == want[k][0])
				break;
		CHECK(i < m);
		if (i < m && cmd[i] != want[k][1]) {
			fprintf(stderr, "reg 0x%03x: 0x%08x, vendor 0x%08x\n", want[k][0], cmd[i],
				want[k][1]);
			test_failures++;
		}
	}
}

static const struct di_ch_bufs bufs = { 1, 0x1000000, 0x1001000, 0x1001200, 0x1002000 };

static void test_jobs(void)
{
	struct video_property_t pp[16];
	struct video_properties_t ps;
	struct di_vg_param p;
	struct di_job_bufs b = { 0x07000000, { 0x07800000, 0 } };
	struct di_refs refs = { 0 };
	struct dei321_config_s c;
	struct di_iq q;

	di_iq_default(&q);
	props(pp, &ps, 960, 480, 2, 0x10, 0x20);
	CHECK_EQ(di_parse_props(&ps, &p), 0);
	CHECK_EQ(di_check_param(&p, 960), 0);
	di_build_cfg(&c, &p, &b, &q, &bufs, &refs, 0);
	compare(&c, vendor_960h, sizeof(vendor_960h) / sizeof(vendor_960h[0]));
	CHECK_EQ(c.dma_param.pmmb_addr, bufs.pmmb);

	/* TMNR and GMM on; the reference reserved by the first frame */
	q.tmnr_en = 1;
	q.gmm_en = 1;
	props(pp, &ps, 720, 576, 1, 0x20, 0x31);
	CHECK_EQ(di_parse_props(&ps, &p), 0);
	CHECK_EQ(di_check_param(&p, 960), 0);
	refs.cnt = 1;
	refs.addr[0][0] = 0x07000000;
	refs.addr[0][1] = 0x07000000 + 720 * 2;
	b.src_pa = 0x07100000;
	di_build_cfg(&c, &p, &b, &q, &bufs, &refs, 0);
	compare(&c, vendor_tmnr2, sizeof(vendor_tmnr2) / sizeof(vendor_tmnr2[0]));

	/* the reference states, as the vendor's three frames */
	refs.cnt = 0;
	di_build_cfg(&c, &p, &b, &q, &bufs, &refs, 0);
	CHECK_EQ(c.glb_ctl.tmnr_rlt_w, 0);
	CHECK_EQ(c.dma_param.top_ref_r_addr, 0x07100000);
	CHECK_EQ(c.dma_param.top_ref_w_addr, 0);
	refs.cnt = 2;
	di_build_cfg(&c, &p, &b, &q, &bufs, &refs, 0);
	CHECK_EQ(c.glb_ctl.tmnr_rlt_w, 1);
	CHECK_EQ(c.dma_param.top_ref_r_addr, 0x07000000);
	CHECK_EQ(c.dma_param.bot_ref_w_addr, 0x07000000 + 1440);

	/* no state buffers: no TMNR, GMM or PMMB */
	{
		struct di_ch_bufs none = { 0 };

		di_build_cfg(&c, &p, &b, &q, &none, &refs, 0);
		CHECK_EQ(c.glb_ctl.tmnr_en, 0);
		CHECK_EQ(c.glb_ctl.gmm_en, 0);
		CHECK_EQ(c.glb_ctl.pmmb_en, 0);
		CHECK_EQ(c.glb_ctl.spdi_en, 1);
	}
	/* progressive source: bottom plane at bg_w * bg_h (bytes, as the vendor) */
	props(pp, &ps, 720, 576, 0, 0x20, 0x30);
	CHECK_EQ(di_parse_props(&ps, &p), 0);
	di_build_cfg(&c, &p, &b, &q, &bufs, &refs, 0);
	CHECK_EQ(c.src_type, SRC_TYPE_YUV422_PRO);
	CHECK_EQ(c.dma_param.bot_src_addr, 0x07100000 + 720 * 576);
}

static void test_checks(void)
{
	struct video_property_t pp[16];
	struct video_properties_t ps;
	struct di_vg_param p;

	props(pp, &ps, 1920, 544, 1, 0x20, 0x20);
	CHECK_EQ(di_parse_props(&ps, &p), 0);
	CHECK_EQ(di_check_param(&p, 960), DI_PTY_ERR_WIDTH);	/* every board's max_h_size */
	CHECK_EQ(di_check_param(&p, 1920), 0);			/* two stripes */
	CHECK_EQ(di_stripes(1920), 2);
	CHECK_EQ(di_stripe_w(1000, 1), 40);

	props(pp, &ps, 720, 540, 1, 0x20, 0x20);	/* 1080i-like: not 16 lines */
	di_parse_props(&ps, &p);
	CHECK_EQ(di_check_param(&p, 960), DI_PTY_ERR_ALIGN);
	props(pp, &ps, 720, 576, 1, 0x21, 0x20);	/* compressed: x, w by 32 */
	di_parse_props(&ps, &p);
	CHECK_EQ(di_check_param(&p, 960), DI_PTY_ERR_ALIGN);
	props(pp, &ps, 704, 576, 1, 0x21, 0x20);
	di_parse_props(&ps, &p);
	CHECK_EQ(di_check_param(&p, 960), 0);
	props(pp, &ps, 720, 576, 1, 0x20, 0x20);
	pp[7].value = (720 << 16) | 288;		/* destination height differs */
	di_parse_props(&ps, &p);
	CHECK_EQ(di_check_param(&p, 960), DI_PTY_ERR_BOUND);
	pp[7].value = (360 << 16) | 576;		/* its width is not read */
	di_parse_props(&ps, &p);
	CHECK_EQ(di_check_param(&p, 960), 0);
	pp[2].value = (16 << 16) | 0;			/* window past the buffer */
	di_parse_props(&ps, &p);
	CHECK_EQ(di_check_param(&p, 960), DI_PTY_ERR_BOUND);

	/* 13-bit buffer sizes; a window far down a buffer that big */
	props(pp, &ps, 720, 576, 1, 0x20, 0x20);
	pp[1].value = (720 << 16) | 8192;
	pp[2].value = 8000;
	pp[6].value = (720 << 16) | 8192;
	pp[5].value = 8000;
	di_parse_props(&ps, &p);
	CHECK_EQ(di_check_param(&p, 960), DI_PTY_ERR_BOUND);
	pp[1].value = (720 << 16) | 8190;
	pp[2].value = 7600;
	pp[6].value = (720 << 16) | 8190;
	pp[5].value = 7600;
	di_parse_props(&ps, &p);
	CHECK_EQ(di_check_param(&p, 960), 0);

	/* the buffers hold the fields and the destination pictures */
	{
		struct di_job_bufs b = { 0x07000000, { 0x07800000, 0 } };
		unsigned int dsz[2] = { 720 * 576 * 2, 0 };

		props(pp, &ps, 720, 576, 1, 0x20, 0x20);	/* a frame of interleaved fields */
		di_parse_props(&ps, &p);
		CHECK(di_bufs_check(&p, &b, 720 * 576 * 2, dsz) == NULL);
		CHECK(di_bufs_check(&p, &b, 720 * 576 * 2 - 1, dsz) != NULL);
		dsz[0]--;
		CHECK(di_bufs_check(&p, &b, 720 * 576 * 2, dsz) != NULL);
		dsz[0]++;
		b.dst_pa[1] = 0x07900000;			/* channel 1 without room */
		CHECK(di_bufs_check(&p, &b, 720 * 576 * 2, dsz) != NULL);
		b.dst_pa[1] = 0;
		b.src_pa = 0xfff80000;				/* past 4 GiB */
		CHECK(di_bufs_check(&p, &b, 720 * 576 * 2, dsz) != NULL);
		b.src_pa = 0x07000000;
		props(pp, &ps, 720, 576, 0, 0x10, 0x20);	/* fields in planes; 4:2:0 out */
		di_parse_props(&ps, &p);
		dsz[0] = 720 * 576 * 3 / 2;
		CHECK(di_bufs_check(&p, &b, 720 * 576 * 2, dsz) == NULL);
		CHECK(di_bufs_check(&p, &b, 720 * 576 * 2 - 1, dsz) != NULL);
		dsz[0]--;
		CHECK(di_bufs_check(&p, &b, 720 * 576 * 2, dsz) != NULL);
		props(pp, &ps, 704, 576, 1, 0x21, 0x20);	/* compressed 4:2:2 */
		di_parse_props(&ps, &p);
		dsz[0] = 576 * 22 * 0x30;
		CHECK(di_bufs_check(&p, &b, 704 * 576 * 2, dsz) == NULL);
		dsz[0]--;
		CHECK(di_bufs_check(&p, &b, 704 * 576 * 2, dsz) != NULL);
	}

	props(pp, &ps, 720, 576, 1, 0x20, 0x20);
	pp[0].value = 0x10;
	CHECK_EQ(di_parse_props(&ps, &p), DI_PTY_ERR_SRC_FMT);
	props(pp, &ps, 720, 576, 1, 0x35, 0x20);
	CHECK_EQ(di_parse_props(&ps, &p), DI_PTY_ERR_DST_FMT);
	props(pp, &ps, 720, 576, 3, 0x20, 0x20);
	di_parse_props(&ps, &p);
	CHECK_EQ(di_check_param(&p, 960), DI_PTY_ERR_SRC_FMT);
}

static void test_modes(void)
{
	u16 th[9];

	CHECK_EQ(di_didn_func(0x00), 0);
	CHECK_EQ(di_didn_func(0x10), DI_FUNC_TMDI);
	CHECK_EQ(di_didn_func(0x20), DI_FUNC_SPDI);
	CHECK_EQ(di_didn_func(0x31), DI_FUNC_TMNR | DI_FUNC_SPDI | DI_FUNC_TMDI);
	CHECK_EQ(di_tmnr_on(0, DI_FUNC_TMNR), 1);
	CHECK_EQ(di_tmnr_on(0, 0), 0);
	CHECK_EQ(di_tmnr_on(1, 0), 1);
	CHECK_EQ(di_tmnr_on(2, DI_FUNC_TMNR), 0);
	/* the vendor's thresholds for 720x576, mult 3 (its 0x07c..0x08c) */
	di_tmnr_motion_th(th, 3, 720, 576);
	CHECK_EQ(th[0], 96);
	CHECK_EQ(th[1], 122);
	CHECK_EQ(th[2], 103);
	CHECK_EQ(th[8], 103);
	di_tmnr_motion_th(th, 3, 960, 488);
	CHECK_EQ(th[6], 8 * 3);
	CHECK_EQ(th[2], 92 * 3 * 32 / 100);
}

static void test_hw_info(void)
{
	/* the vendor's answers (tools/di_ioctl on kflow_di.ko 1.1.6) */
	static const struct {
		unsigned int fmt, min_w;
		unsigned char al[6];
	} want[] = {
		{ 0x20, 144, { 4, 2, 4, 2, 16, 16 } },
		{ 0x21, 160, { 32, 2, 32, 2, 32, 16 } },
		{ 0x10, 144, { 8, 2, 8, 2, 16, 16 } },
		{ 0x11, 160, { 32, 2, 32, 2, 32, 16 } },
		{ 0x22, 144, { 16, 16, 16, 16, 16, 16 } },
		{ 0x12, 144, { 16, 16, 16, 16, 16, 16 } },
	};
	di_hw_info_t h;
	unsigned int i;

	CHECK_EQ(sizeof(di_hw_info_t), 40);
	CHECK_EQ(DI_IOC_GET_HW_SPEC_INFO, 0xc02878db);
	for (i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
		memset(&h, 0, sizeof(h));
		h.feature = i & 1;
		h.src_fmt = 0x20;
		h.dst_fmt = want[i].fmt;
		di_hw_info(&h);
		CHECK_EQ(h.src.min_w, want[i].min_w);
		CHECK_EQ(h.src.min_h, 48);
		CHECK_EQ(h.src.max_w, 960);
		CHECK_EQ(h.src.max_h, 960);
		CHECK_EQ(h.src.bg_w, 4);
		CHECK_EQ(h.src.bg_h, 4);
		CHECK_EQ(h.src.x, 2);
		CHECK_EQ(h.src.y, 4);
		CHECK_EQ(h.dst.min_w, want[i].min_w);
		CHECK_EQ(h.dst.max_h, 960);
		CHECK(!memcmp(&h.dst.bg_w, want[i].al, 6));
	}
}

static void test_defaults(void)
{
	struct di_iq q;

	di_iq_default(&q);
	CHECK_EQ(q.gmm.gmm_alpha, 32);
	CHECK_EQ(q.gmm.gmm_prune, -8207);
	CHECK_EQ(q.tmnr.y_var, 20);
	CHECK_EQ(q.tmnr.suppress_strength, 24);
	CHECK_EQ(q.die.mmb_scene_change_th, 1080);
	CHECK_EQ(q.die.md_th, 10);
	CHECK_EQ(q.tmnr_en, 0);
	CHECK_EQ(q.gmm_en, 0);
	CHECK_EQ(sizeof(fd_di_die_param_t), 120);
	CHECK_EQ(sizeof(fd_di_tmnr_param_t), 28);
	CHECK_EQ(DI_IOC_SET_DIE_INFO, 0x40047868);
}

int main(void)
{
	test_jobs();
	test_checks();
	test_modes();
	test_hw_info();
	test_defaults();
	TEST_DONE();
}
