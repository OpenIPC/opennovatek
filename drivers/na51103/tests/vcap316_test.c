// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_vcap316: LLI command words, scaler math, DMA
 * geometry, job properties and checks, per-path registers (against the
 * 1080p25 BT.1120 bring-up of docs/vcap316-hw.md section 9), frame status
 * decoding, frame-rate control and VI register values.
 */
#include <stddef.h>
#include "host.h"
#include "../vcap316/vcap_logic.c"

static void test_lli(void)
{
	/* bring-up step 46: T+2 UPDATE DMA_ADDR0 of ch 0 path 0 */
	CHECK_EQ(vcap_lli_ctrl_reg(LLI_OP_UPDATE, 0, 0xf, 0x1b0), 0x2 << 29 | 0xf << 20 | 0x1b0);
	CHECK_EQ(vcap_lli_ctrl_ptr(LLI_OP_STATUS0, 0, 0, 0), 1u << 29);
	CHECK_EQ(vcap_lli_ctrl_ptr(LLI_OP_STATUS1, 5, 3, 0), 3u << 29 | 5 << 24 | 3 << 22);
	CHECK_EQ(vcap_lli_ctrl_ptr(LLI_OP_NEXT_LLI, 0, 0, LLI_SLOT_OFF(0x25)),
		 4u << 29 | (0x10000 + 0x25 * 8));
	CHECK_EQ(vcap_lli_op(vcap_lli_ctrl_ptr(LLI_OP_NEXT_CMD, 15, 1, 0x10008)), LLI_OP_NEXT_CMD);
	/* step 19: the NULL of path p: SUBCH halfword, be 3 / C */
	CHECK_EQ(vcap_lli_null_ctrl(0, 0), 0x3 << 20 | 0x0);
	CHECK_EQ(vcap_lli_null_ctrl(0, 1), 0xc << 20 | 0x0);
	CHECK_EQ(vcap_lli_null_ctrl(0, 3), 0xc << 20 | 0x4);
	CHECK_EQ(vcap_lli_null_ctrl(2, 2), 2 << 24 | 0x3 << 20 | (2 * 0x240 + 4));
	CHECK_EQ(vcap_be_mask(0x3), 0xffff);
	CHECK_EQ(vcap_be_mask(0xc), 0xffff0000u);
	CHECK_EQ(vcap_be_mask(0x5), 0x00ff00ff);
	CHECK_EQ(vcap_half_val(1, 0x802), 0x08020000);
	CHECK_EQ(vcap_half_val(0, 0x802), 0x802);
	CHECK_EQ(vcap_fd(0, 5, 2), 0x10005002);
}

static void test_scaler(void)
{
	struct vcap_ioc_scaler_rule_t r[VCAP_SD_RULES];
	int i;

	CHECK_EQ(vcap_sd_h_divisor(1920, 1920), 0x1000);
	CHECK_EQ(vcap_sd_h_divisor(1920, 960), 0x800);
	CHECK_EQ(vcap_sd_h_divisor(1920, 900), 0x555);
	CHECK_EQ(vcap_sd_h_divisor(1920, 480), 0x400);
	CHECK_EQ(vcap_sd_h_divisor(1920, 240), 0x200);
	CHECK_EQ(vcap_sd_v_divisor(1080, 540, 0), 0x800);
	CHECK_EQ(vcap_sd_v_divisor(1080, 720, 1), 0x555);
	CHECK_EQ(vcap_sd_v_divisor(1080, 540, 1), 0x400);
	CHECK_EQ(vcap_sd_h_average(100, 100), 0x08);
	CHECK_EQ(vcap_sd_h_average(200, 100), 0x18);
	CHECK_EQ(vcap_sd_h_average(300, 100), 0x1c);
	CHECK_EQ(vcap_sd_h_average(250, 100), 0x38);
	CHECK_EQ(vcap_sd_h_average(500, 100), 0x3e);
	CHECK_EQ(vcap_sd_h_average(800, 100), 0xff);
	CHECK_EQ(vcap_sd_v_average(300, 100, 0), 7);
	CHECK_EQ(vcap_sd_v_average(150, 100, 1), 7);
	CHECK_EQ(vcap_sd_v_average(400, 100, 0), 0xf);
	CHECK_EQ(vcap_sd_step(1920, 1920), 0x1000);
	CHECK_EQ(vcap_sd_step(1920, 960), 1919 * 4096 / 959);
	CHECK_EQ(vcap_sd_step(4000, 100), 0xffff);
	CHECK_EQ(vcap_sd_rule_index(100, 100), 0);
	CHECK_EQ(vcap_sd_rule_index(125, 100), 1);
	CHECK_EQ(vcap_sd_rule_index(126, 100), 2);
	CHECK_EQ(vcap_sd_rule_index(200, 100), 4);
	CHECK_EQ(vcap_sd_rule_index(400, 100), 12);
	CHECK_EQ(vcap_sd_rule_index(450, 100), 13);
	CHECK_EQ(vcap_sd_rule_index(700, 100), 15);
	CHECK_EQ(vcap_sd_rule_index(800, 100), 16);
	vcap_sd_default_rules(r);
	CHECK_EQ(r[0].h_coef[3], 64);
	CHECK_EQ(r[6].h_coef[0], 1);
	CHECK_EQ(r[13].h_coef[3], 24);
	CHECK_EQ(r[1].v_coef[2], 20);
	CHECK_EQ(r[0].v_coef[3], 64);
	for (i = 0; i < VCAP_SD_RULES; i++) {
		CHECK_EQ(r[i].map_select, 1);
		if (i != 13)	/* the vendor's rule 13 H_COEF is not unity gain */
			CHECK_EQ(2 * (r[i].h_coef[0] + r[i].h_coef[1] + r[i].h_coef[2]) + r[i].h_coef[3], 64);
		CHECK_EQ(2 * (r[i].v_coef[0] + r[i].v_coef[1] + r[i].v_coef[2]) + r[i].v_coef[3], 64);
	}
	/* step 44: {0,0,0,64} -> 0, 0x00400000 */
	CHECK_EQ(vcap_sd_coef_word(0, 0), 0);
	CHECK_EQ(vcap_sd_coef_word(0, 64), 0x00400000);
	CHECK_EQ(vcap_sd_coef_word(-1, 2), 0x000203ff);
}

static void test_dma(void)
{
	struct vcap_dma_geo g;

	/* YUV420 1920x1080 at the buffer origin (step 46) */
	CHECK_EQ(vcap_dma_geometry(0x1000000, 1, 0, 1920, 1080, 0, 0, 1920, 0, &g), 0);
	CHECK_EQ(g.addr0, 0x1000000);
	CHECK_EQ(g.addr1, 0x1000000);
	CHECK_EQ(g.skip, 0);
	CHECK_EQ(g.uvofs, 1920 * 1080);
	CHECK_EQ(g.line_px, 1920);
	/* YUV420 placed at (64, 100) in a 1920x1080 background */
	vcap_dma_geometry(0x1000000, 1, 0, 1920, 1080, 64, 100, 640, 0, &g);
	CHECK_EQ(g.addr0, 0x1000000 + 1920 * 100 + 64);
	CHECK_EQ(g.skip, 1920 - 640);
	CHECK_EQ(g.uvofs, 1920 * 1080 - 1920 * 50);
	/* YUV422 at (8, 2): 2 bytes a pixel */
	vcap_dma_geometry(0x2000000, 0, 0, 720, 576, 8, 2, 704, 0, &g);
	CHECK_EQ(g.addr0, 0x2000000 + (720 * 2 + 8) * 2);
	CHECK_EQ(g.skip, (720 - 704) * 2);
	CHECK_EQ(g.uvofs, 0);
	/* YUV422, two fields into one frame */
	vcap_dma_geometry(0x2000000, 0, 0, 720, 576, 0, 0, 720, 1, &g);
	CHECK_EQ(g.addr1, 0x2000000 + 720 * 2);
	CHECK_EQ(g.skip, 720 * 2);
	/* YUV420, two fields into one frame: Y and CbCr both a line apart */
	CHECK_EQ(vcap_dma_geometry(0x2000000, 1, 0, 720, 576, 0, 0, 720, 1, &g), 0);
	CHECK_EQ(g.addr1, 0x2000000 + 720);
	CHECK_EQ(g.skip, 720);
	CHECK_EQ(g.uvofs, 720 * 576);
	CHECK(vcap_dma_geometry(0, 0, 0, 720, 576, 0, 0, 721 + 3, 0, &g) < 0);
	/*
	 * YUV420 SCE: HDAL's 3/4 layout (FORMAT_SIZE_YUV420_SCE), as the
	 * vendor's tasklet computes it: the AHB80N16T-LM-V2 live view's
	 * 320x256 tile in a 92160-byte buffer: lines of 240 bytes, DMA_W 240,
	 * the CbCr at 240 * 256 -- the picture ends at the buffer's end
	 */
	CHECK_EQ(vcap_dma_geometry(0x3000000, 1, 1, 320, 256, 0, 0, 320, 0, &g), 0);
	CHECK_EQ(g.addr0, 0x3000000);
	CHECK_EQ(g.line_px, 240);
	CHECK_EQ(g.skip, 0);
	CHECK_EQ(g.uvofs, 240 * 256);
	CHECK_EQ(g.uvofs + 240 * 128, 92160);
	/* 960 wide (Sofia's main stream's 720 line), placed at (64, 2) of 1920x1080 */
	CHECK_EQ(vcap_dma_geometry(0x3000000, 1, 1, 1920, 1080, 64, 2, 960, 0, &g), 0);
	CHECK_EQ(g.addr0, 0x3000000 + 1440 * 2 + 48);
	CHECK_EQ(g.line_px, 720);
	CHECK_EQ(g.skip, 1440 - 720);
	CHECK_EQ(g.uvofs, 1440 * 1080 - 1440);
	/* 352 wide: a 272-byte line (HDAL's), DMA_W (352 / 32) * 24 */
	CHECK_EQ(vcap_dma_geometry(0x3000000, 1, 1, 352, 288, 0, 0, 352, 0, &g), 0);
	CHECK_EQ(g.line_px, 264);
	CHECK_EQ(g.skip, 272 - 264);
	CHECK_EQ(g.uvofs, 272 * 288);
}

static struct video_property_t props[16];

static void set_props(u32 fmt, u32 w, u32 h, u32 bgw, u32 bgh)
{
	memset(props, 0, sizeof(props));
	props[0].id = 0x100; props[0].value = fmt;
	props[1].id = 0x102; props[1].value = w << 16 | h;
	props[2].id = 0x103; props[2].value = bgw << 16 | bgh;
	props[3].id = 0x101; props[3].value = 0;
	props[4].id = 0x201; props[4].value = 25;
	props[5].id = 0x999; props[5].value = 7;	/* unknown ids are ignored */
}

static void test_job(void)
{
	struct vcap_job_prm jp;

	set_props(VCAP_FMT_YUV422, 320, 240, 320, 240);
	vcap_job_parse(props, 16, &jp);
	CHECK_EQ(jp.fmt, 0x20);
	CHECK_EQ(jp.dst_w, 320);
	CHECK_EQ(jp.dst_h, 240);
	CHECK_EQ(jp.bg_w, 320);
	CHECK_EQ(jp.target_fps, 25);
	CHECK_EQ(vcap_job_check(&jp, 0x2000000, 320 * 240 * 2), VCAP_JOB_OK);
	CHECK_EQ(vcap_job_check(&jp, 0x2000000, 320 * 240 * 2 - 1), VCAP_JOB_ERR_SIZE);
	CHECK_EQ(vcap_job_check(&jp, 0x2000000, 0), VCAP_JOB_OK);	/* size unknown */
	CHECK_EQ(vcap_job_check(&jp, 0, 0), VCAP_JOB_ERR_ADDR);
	CHECK_EQ(vcap_job_check(&jp, 0xffffffff, 0), VCAP_JOB_ERR_ADDR);
	CHECK_EQ(vcap_job_check(&jp, 0x2000004, 0), VCAP_JOB_ERR_ALIGN);
	jp.cap_feature = 4;
	CHECK_EQ(vcap_job_check(&jp, 0x2000000, 0), VCAP_JOB_ERR_METHOD);
	jp.cap_feature = 0;
	jp.dst_x = 8;
	CHECK_EQ(vcap_job_check(&jp, 0x2000000, 0), VCAP_JOB_ERR_DIM);
	set_props(VCAP_FMT_YUV420, 1920, 1080, 1920, 1080);
	vcap_job_parse(props, 16, &jp);
	CHECK_EQ(vcap_job_check(&jp, 0x2000000, 1920 * 1080 * 3 / 2), VCAP_JOB_OK);
	CHECK_EQ(vcap_job_check(&jp, 0x2000000, 1920 * 1080), VCAP_JOB_ERR_SIZE);
	/* a buffer-size property narrows the buffer, it cannot widen it */
	jp.buf_size = 1920 * 1080 * 3;
	CHECK_EQ(vcap_job_check(&jp, 0x2000000, 1920 * 1080), VCAP_JOB_ERR_SIZE);
	jp.buf_size = 1920 * 1080;
	CHECK_EQ(vcap_job_check(&jp, 0x2000000, 1920 * 1080 * 3 / 2), VCAP_JOB_ERR_SIZE);
	jp.buf_size = 0;
	/* an offset past the buffer, an address + offset that wraps */
	jp.buf_offset = 1920 * 1080 * 3 / 2;
	CHECK_EQ(vcap_job_check(&jp, 0x2000000, 1920 * 1080 * 3 / 2), VCAP_JOB_ERR_SIZE);
	jp.buf_offset = 0xfe000000u;
	CHECK_EQ(vcap_job_check(&jp, 0x2000000, 0), VCAP_JOB_ERR_ADDR);
	jp.buf_offset = 0;
	/* 65535-wide backgrounds: sizes past 32 bits are not wrapped */
	set_props(VCAP_FMT_YUV422, 64, 64, 0xfff8, 0xfff8);
	vcap_job_parse(props, 16, &jp);
	jp.dst_y = 0xff00;
	CHECK_EQ(vcap_job_check(&jp, 0x2000000, 0x10000), VCAP_JOB_ERR_SIZE);
	CHECK_EQ(vcap_job_check(&jp, 0x2000000, 0), VCAP_JOB_ERR_ADDR);
	set_props(VCAP_FMT_YUV422_MB, 320, 240, 320, 240);
	vcap_job_parse(props, 16, &jp);
	CHECK_EQ(vcap_job_check(&jp, 0x2000000, 0), VCAP_JOB_ERR_FMT);
	/* the list ends at the first id 0 */
	set_props(VCAP_FMT_YUV422, 320, 240, 320, 240);
	props[1].id = 0;
	vcap_job_parse(props, 16, &jp);
	CHECK_EQ(jp.dst_w, 0);
}

/* bring-up steps 44 and 46: 1080p BT.1120, YUV420, no scaling, path 0 */
static void test_path_1080p(void)
{
	static u32 sce_ch[VCAP_CH_STRIDE / 4];
	struct vcap_ioc_scaler_rule_t r[VCAP_SD_RULES];
	struct vcap_in in = { 1920, 1080, 1, 25 };
	struct vcap_frame_regs fr;
	struct vcap_job_prm jp;
	u32 ch[VCAP_CH_STRIDE / 4];

	memset(ch, 0, sizeof(ch));
	vcap_sd_default_rules(r);
	set_props(VCAP_FMT_YUV420, 1920, 1080, 1920, 1080);
	vcap_job_parse(props, 16, &jp);
	CHECK_EQ(vcap_path_compute(&in, &jp, 0x3000000, r, NULL, 0, ch, &fr), VCAP_PATH_OK);
#define C(off) ch[(off) / 4]
	CHECK_EQ(C(CH_SC_X(0)), 1920 << 16);
	CHECK_EQ(C(CH_SC_Y(0)), 1080 << 16);
	CHECK_EQ(C(CH_SD_CTRL(0)), 0x100);
	CHECK_EQ(C(CH_SD_STEP(0)), 0x10001000);
	CHECK_EQ(C(CH_SD_DIV(0)), 0x10001000);
	CHECK_EQ(C(CH_SD_AVG(0)), 0x0208);
	CHECK_EQ(C(CH_SD_HCOEF(0, 0)), 0);
	CHECK_EQ(C(CH_SD_HCOEF(0, 1)), 0x00400000);
	CHECK_EQ(C(CH_SD_VCOEF(0, 1)), 0x00400000);
	CHECK_EQ(C(CH_SD_OUT(0)), 1080 << 16 | 1920);
	CHECK_EQ(C(CH_TC_X(0)), 1919 << 16);
	CHECK_EQ(C(CH_TC_Y(0)), 1079 << 16);
	CHECK_EQ(C(CH_DMA_W(0)) & 0xffff, 1920);
	CHECK_EQ(fr.addr0, 0x3000000);
	CHECK_EQ(fr.addr1, 0x3000000);
	CHECK_EQ(fr.skip, 0);
	CHECK_EQ(fr.uvofs, 1920 * 1080);
	CHECK_EQ(fr.subch, SUBCH_RUN | SUBCH_YUV420 | SUBCH_BYPASS);	/* 0x0803 */

	/*
	 * The AHB80N04R-MH-V3 App's live view (path 2, disp0_cap_out): 1080p
	 * scaled to a 1280x1024 YUV420 SCE picture in HDAL's 1474560-byte
	 * buffer (3/4 of the plain 1966080). Written plain, the frame ran
	 * 491520 bytes into the next buffer of the pool, the frame the VPE
	 * was reading or about to read: the torn live view. In the SCE layout
	 * it ends at its buffer's end.
	 */
	set_props(VCAP_FMT_YUV420_SCE, 1280, 1024, 1280, 1024);
	vcap_job_parse(props, 16, &jp);
	CHECK_EQ(vcap_path_compute(&in, &jp, 0x5000000, r, NULL, 2, sce_ch, &fr), VCAP_PATH_OK);
	CHECK_EQ(sce_ch[CH_DMA_W(2) / 4] & 0xffff, 960);
	CHECK_EQ(sce_ch[CH_DMA_CW(2) / 4] & 0xffff, 960);
	CHECK_EQ(fr.subch & (SUBCH_SCE | SUBCH_YUV420), SUBCH_SCE | SUBCH_YUV420);
	CHECK_EQ(fr.addr0, 0x5000000);
	CHECK_EQ(fr.skip, 0);
	CHECK_EQ(fr.uvofs, 960 * 1024);
	CHECK_EQ(fr.uvofs + 960 * 1024 / 2, 1474560);
	/* the main stream (path 0, enc_cap_out): 1920x1080 SCE in 2332800 bytes */
	set_props(VCAP_FMT_YUV420_SCE, 1920, 1080, 1920, 1080);
	vcap_job_parse(props, 16, &jp);
	CHECK_EQ(vcap_path_compute(&in, &jp, 0x3000000, r, NULL, 0, sce_ch, &fr), VCAP_PATH_OK);
	CHECK_EQ(sce_ch[CH_DMA_W(0) / 4] & 0xffff, 1440);
	CHECK_EQ(fr.uvofs + 1440 * 1080 / 2, 2332800);

	/* path 1, YUV422 640x360 sub stream: odd path in the high halfwords */
	set_props(VCAP_FMT_YUV422, 640, 360, 640, 360);
	vcap_job_parse(props, 16, &jp);
	CHECK_EQ(vcap_path_compute(&in, &jp, 0x3800000, r, NULL, 1, ch, &fr), VCAP_PATH_OK);
	CHECK_EQ(C(CH_DMA_W(1)), 640u << 16 | 1920);
	CHECK_EQ(C(CH_SD_OUT(1)), 360 << 16 | 640);
	CHECK_EQ(C(CH_SD_STEP(1)), (1079 * 4096 / 359) << 16 | (1919 * 4096 / 639));
	CHECK_EQ(C(CH_SD_DIV(1)), 0x555 << 16 | 0x555);
	CHECK_EQ(C(CH_SD_HCOEF(1, 0)), vcap_sd_coef_word(2, 7));	/* rule 8, 1/3 */
	CHECK_EQ(fr.subch, SUBCH_RUN);
	CHECK_EQ(fr.skip, 0);
	/* the SD_CTRL step offset: 0x800 - hstep / 2, in [31:14] */
	CHECK_EQ(C(CH_SD_CTRL(1)) >> 14, (0x800 - (1919 * 4096 / 639) / 2) & 0x3ffff);

	/* up-scaling and an oversized crop are refused */
	set_props(VCAP_FMT_YUV422, 3840, 2160, 3840, 2160);
	vcap_job_parse(props, 16, &jp);
	CHECK_EQ(vcap_path_compute(&in, &jp, 0x3800000, r, NULL, 2, ch, &fr), VCAP_PATH_ERR_RATIO);
	set_props(VCAP_FMT_YUV422, 640, 360, 640, 360);
	vcap_job_parse(props, 16, &jp);
	jp.src_w = 2000;
	CHECK_EQ(vcap_path_compute(&in, &jp, 0x3800000, r, NULL, 2, ch, &fr), VCAP_PATH_ERR_SC);
	jp.src_w = 0;
	jp.crop_w = 700;
	jp.crop_h = 100;
	CHECK_EQ(vcap_path_compute(&in, &jp, 0x3800000, r, NULL, 2, ch, &fr), VCAP_PATH_ERR_TC);
#undef C
}

/* interlaced 720x576 into one YUV422 frame: fields interleave */
static void test_path_interlaced(void)
{
	struct vcap_ioc_scaler_rule_t r[VCAP_SD_RULES];
	struct vcap_in in = { 720, 576, 0, 25 };
	struct vcap_frame_regs fr;
	struct vcap_job_prm jp;
	u32 ch[VCAP_CH_STRIDE / 4];

	memset(ch, 0, sizeof(ch));
	vcap_sd_default_rules(r);
	set_props(VCAP_FMT_YUV422, 720, 576, 720, 576);
	vcap_job_parse(props, 16, &jp);
	CHECK_EQ(vcap_path_compute(&in, &jp, 0x4000000, r, NULL, 0, ch, &fr), VCAP_PATH_OK);
	CHECK_EQ(ch[CH_SC_Y(0) / 4], 288 << 16);
	CHECK_EQ(ch[CH_SD_OUT(0) / 4], 288 << 16 | 720);
	CHECK_EQ(ch[CH_TC_Y(0) / 4], 287 << 16);
	CHECK_EQ(fr.addr1, 0x4000000 + 720 * 2);
	CHECK_EQ(fr.skip, 720 * 2);
	CHECK(fr.subch & SUBCH_FIELD);
	/* one field only */
	jp.cap_feature = VCAP_METHOD_FIELD;
	jp.dst_h = 288;
	CHECK_EQ(vcap_path_compute(&in, &jp, 0x4000000, r, NULL, 0, ch, &fr), VCAP_PATH_OK);
	CHECK_EQ(fr.addr1, fr.addr0);
	CHECK_EQ(fr.skip, 0);
	/* YUV420 frame from interlaced input */
	set_props(VCAP_FMT_YUV420, 720, 576, 720, 576);
	vcap_job_parse(props, 16, &jp);
	CHECK_EQ(vcap_path_compute(&in, &jp, 0x4000000, r, NULL, 0, ch, &fr), VCAP_PATH_OK);
	CHECK_EQ(fr.addr1, 0x4000000 + 720);
	CHECK_EQ(fr.skip, 720);
	CHECK_EQ(fr.uvofs, 720 * 576);
	CHECK(fr.subch & SUBCH_YUV420);
}

/* SCALER_SET_PARAM overrides and border extension */
static void test_path_ext(void)
{
	struct vcap_ioc_scaler_rule_t r[VCAP_SD_RULES];
	struct vcap_in in = { 1920, 1080, 1, 25 };
	struct vcap_sd_override ov = { 1, 1, 0, 0x123, { 1, 2, 3, 52 }, { 4, 5, 6, 34 } };
	struct vcap_frame_regs fr;
	struct vcap_job_prm jp;
	u32 ch[VCAP_CH_STRIDE / 4], l, rr, t, b, w, h;

	memset(ch, 0, sizeof(ch));
	vcap_sd_default_rules(r);
	set_props(VCAP_FMT_YUV422, 960, 540, 960, 540);
	vcap_job_parse(props, 16, &jp);
	CHECK_EQ(vcap_path_compute(&in, &jp, 0x5000000, r, &ov, 0, ch, &fr), VCAP_PATH_OK);
	CHECK_EQ(ch[CH_SD_HCOEF(0, 0) / 4], vcap_sd_coef_word(1, 2));
	CHECK_EQ(ch[CH_SD_VCOEF(0, 1) / 4], vcap_sd_coef_word(6, 34));
	CHECK_EQ(ch[CH_SD_CTRL(0) / 4], 0x123 << 14);		/* map 0, manual offset */
	ov.coef_adj = 3;					/* manual H only */
	CHECK_EQ(vcap_path_compute(&in, &jp, 0x5000000, r, &ov, 0, ch, &fr), VCAP_PATH_OK);
	CHECK_EQ(ch[CH_SD_HCOEF(0, 0) / 4], vcap_sd_coef_word(1, 2));
	CHECK_EQ(ch[CH_SD_VCOEF(0, 1) / 4], vcap_sd_coef_word(r[4].v_coef[2], r[4].v_coef[3]));

	/* manual border: 8 left, 16 right, 4 top, 2 bottom, palette 3, inside dst_dim */
	jp.cap_feature = VCAP_EXT_MANUAL << 20 | 3u << 28;
	jp.ext_h = 8 << 16 | 16;
	jp.ext_v = 4 << 8 | 2;
	CHECK_EQ(vcap_path_compute(&in, &jp, 0x5000000, r, NULL, 0, ch, &fr), VCAP_PATH_OK);
	CHECK_EQ(ch[CH_SD_OUT(0) / 4], (540 - 6) << 16 | (960 - 24));
	CHECK_EQ(ch[CH_EXT_H(0) / 4], 8 | 16 << 16);
	CHECK_EQ(ch[CH_EXT_V(0) / 4], 3 | 4 << 16 | 2 << 24);
	CHECK_EQ(ch[CH_DMA_W(0) / 4] & 0xffff, 960);
	CHECK(fr.subch & SUBCH_EXT);

	/* auto: 1920x1080 into 960x720 keeps 16:9, the rest above and below */
	jp.dst_w = 960;
	jp.dst_h = 720;
	jp.cap_feature = VCAP_EXT_AUTO << 20 | 0xfu << 24;
	w = 960;
	h = 720;
	vcap_ext_sides(&jp, 1920, 1080, &w, &h, &l, &rr, &t, &b);
	CHECK_EQ(w, 960);
	CHECK_EQ(h, 540);
	CHECK_EQ(l + rr, 0);
	CHECK_EQ(t, 90);
	CHECK_EQ(b, 90);
	/* 4:3 source into 16:9: left and right */
	w = 1280;
	h = 720;
	vcap_ext_sides(&jp, 720, 576, &w, &h, &l, &rr, &t, &b);
	CHECK_EQ(w, 900);
	CHECK_EQ(l, 190);
	CHECK_EQ(rr, 190);
	CHECK_EQ(t + b, 0);
	jp.cap_feature = 0;
	vcap_ext_sides(&jp, 720, 576, &w, &h, &l, &rr, &t, &b);
	CHECK_EQ(l + rr + t + b, 0);
}

static void test_status(void)
{
	u32 s0c = vcap_lli_ctrl_ptr(LLI_OP_STATUS0, 3, 2, 0) | 1920;
	u32 s1c = vcap_lli_ctrl_ptr(LLI_OP_STATUS1, 3, 2, 0) | 1 << 14 | 1 << 15 | 1080;
	u32 e;

	CHECK_EQ(vcap_status_decode(0, s0c, s1c, 3, 2, 0x80, &e), VCAP_FRAME_NOT_READY);
	CHECK_EQ(vcap_status_decode(1 | 1 << 5 | 7 << 16, s0c, s1c, 3, 2, 0x80, &e), VCAP_FRAME_OK);
	CHECK_EQ(e, 0);
	CHECK_EQ(vcap_status_decode(1, s0c, s1c, 3, 1, 0x80, &e), VCAP_FRAME_ID_MISMATCH);
	CHECK_EQ(vcap_status_decode(1, s0c, s1c, 2, 2, 0x80, &e), VCAP_FRAME_ID_MISMATCH);
	/* DMA overflow is masked by the default filter, pixel lack is not */
	CHECK_EQ(vcap_status_decode(1 | 1 << 1, s0c, s1c, 3, 2, 0x80, &e), VCAP_FRAME_OK);
	CHECK_EQ(e, VCAP_ERR_DMA_OVF);
	CHECK_EQ(vcap_status_decode(1 | 1 << 9, s0c, s1c, 3, 2, 0x80, &e), VCAP_FRAME_FAIL);
	CHECK_EQ(e, VCAP_ERR_PIXEL_LACK);
	CHECK_EQ(vcap_status_decode(1 | 1 << 9, s0c, s1c, 3, 2, 0x82, &e), VCAP_FRAME_OK);
	CHECK_EQ(vcap_status_decode(1 | 1 << 14, s0c, s1c, 3, 2, 0, &e), VCAP_FRAME_FAIL);
	CHECK_EQ(e, VCAP_ERR_SD_JOB_OVF);
}

static int take_n(struct vcap_fps *f, int frames)
{
	int i, n = 0;

	for (i = 0; i < frames; i++)
		n += vcap_fps_take(f);
	return n;
}

static void test_fps(void)
{
	struct vcap_fps f;

	vcap_fps_setup(&f, 25, 0, 0);
	CHECK_EQ(take_n(&f, 25), 25);
	vcap_fps_setup(&f, 25, 30, 0);
	CHECK_EQ(take_n(&f, 25), 25);
	vcap_fps_setup(&f, 30, 15, 0);
	CHECK_EQ(take_n(&f, 300), 150);
	vcap_fps_setup(&f, 25, 5, 0);
	CHECK(vcap_fps_take(&f));		/* the first frame is taken */
	CHECK_EQ(take_n(&f, 249), 49);
	vcap_fps_setup(&f, 25, 0, 1 << 16 | 3);	/* keep 1 of 3 */
	CHECK_EQ(take_n(&f, 300), 100);
	vcap_fps_setup(&f, 30, 0, 2 << 16);	/* 2 of the input rate */
	CHECK_EQ(take_n(&f, 300), 20);
}

static void test_vi(void)
{
	struct vcap_input_ch_t c;
	struct vcap_in in;

	memset(&c, 0, sizeof(c));
	c.format = VCAP_INPUT_FMT_BT1120;
	c.prog = 1;
	c.width = 1920;
	c.height = 1080;
	c.fps = 25;
	/* step 38 / 39 */
	CHECK_EQ(vcap_vi_ch_cfg(&c), 0x00001411);
	CHECK_EQ(vcap_vi_ch_size(&c, VCAP_IOC_VI_TDM_1CH_BYPASS), 1080 << 16 | 1920);
	/* BT.656 interlaced, odd field first, 4CH mux: field lines, 1920 cap */
	c.format = VCAP_INPUT_FMT_BT656;
	c.prog = 0;
	c.field_order = 1;
	c.width = 720;
	c.height = 576;
	CHECK_EQ(vcap_vi_ch_cfg(&c), 0x6400);
	CHECK_EQ(vcap_vi_ch_size(&c, VCAP_IOC_VI_TDM_4CH_MUX), 288 << 16 | 720);
	c.width = 3840;
	c.h_scaling = 3;
	CHECK_EQ(vcap_vi_ch_size(&c, VCAP_IOC_VI_TDM_4CH_MUX) & 0x1fff, 960);
	c.h_scaling = 0;
	CHECK_EQ(vcap_vi_ch_size(&c, VCAP_IOC_VI_TDM_4CH_MUX) & 0x1fff, 1920);
	CHECK_EQ(vcap_vi_ch_size(&c, VCAP_IOC_VI_TDM_1CH_BYPASS) & 0x1fff, 3840);
	c.width = 720;
	vcap_vi_input(&c, VCAP_IOC_VI_TDM_4CH_MUX, &in);
	CHECK_EQ(in.width, 720);
	CHECK_EQ(in.height, 576);
	CHECK_EQ(in.prog, 0);
	c.format = VCAP_INPUT_FMT_BT656DE;
	CHECK_EQ(vcap_vi_ch_cfg(&c) & 0x107, 0x103);

	CHECK_EQ(vcap_tdm_hw(VCAP_IOC_VI_TDM_1CH_2P_DUP), 4);
	CHECK_EQ(vcap_tdm_hw(VCAP_IOC_VI_TDM_4CH_MUX), 1);
	CHECK_EQ(vcap_tdm_hw(9), 0);
	CHECK_EQ(vcap_tdm_ch_mask(VCAP_IOC_VI_TDM_3CH_2P_MIX1), 0xd);
	CHECK_EQ(vcap_vi_mode_ch_mask(VCAP_IOC_VI_MODE_4CH), 0xf);
	CHECK_EQ(vcap_vi_mode_ch_mask(VCAP_IOC_VI_MODE_1CH), 0x1);
	CHECK_EQ(vcap_vi_mode_ch_mask(0), 0);
	CHECK_EQ(vcap_norm_format(VCAP_IOC_VI_CH_FMT_BT1120, 1, 0, 0), VCAP_INPUT_FMT_BT1120DE);
	CHECK_EQ(vcap_norm_format(VCAP_IOC_VI_CH_FMT_BT656, 1, VCAP_IOC_VI_TDM_1CH_BYPASS, 0),
		 VCAP_INPUT_FMT_BT656DE);
	CHECK_EQ(vcap_norm_format(VCAP_IOC_VI_CH_FMT_BT656, 1, VCAP_IOC_VI_TDM_4CH_MUX, 0),
		 VCAP_INPUT_FMT_BT656);
	CHECK_EQ(vcap_norm_format(VCAP_IOC_VI_CH_FMT_CSI_16BIT, 0, 0, 0), VCAP_INPUT_FMT_CSI_16BIT);
	CHECK_EQ(vcap_norm_format(9, 0, 0, 0), VCAP_INPUT_FMT_BT656);
}

static void test_md(void)
{
	struct vcap_md_region r;
	u32 ch[VCAP_CH_STRIDE / 4], v;
	u8 map[4 * VCAP_MD_ROW_BYTES];

	/* step 43: 1080p, 16x16 MBs, 120 x 67 */
	vcap_md_region_auto(1920, 1080, 0, 0, 0, 0, 0, &r);
	CHECK_EQ(r.size, 16);
	CHECK_EQ(r.x_num, 120);
	CHECK_EQ(r.y_num, 67);
	CHECK_EQ(vcap_md_reg_mb(&r), (67 - 1) << 24 | (120 - 1) << 16 | 16 << 8 | 16);
	CHECK_EQ(vcap_md_reg_start(&r), 0);
	CHECK_EQ(vcap_md_region_check(&r), 0);
	/* above 1080p: 32; capped by the VI mode and the host maxima */
	vcap_md_region_auto(2560, 1440, 0, 0, 0, 0, 0, &r);
	CHECK_EQ(r.size, 32);
	CHECK_EQ(r.x_num, 80);
	vcap_md_region_auto(3840, 2160, 16, 1, 0, 0, 0, &r);
	CHECK_EQ(r.x_num, 120);
	vcap_md_region_auto(3840, 2160, 16, 6, 1, 0, 0, &r);
	CHECK_EQ(r.x_num, 120);
	vcap_md_region_auto(3840, 2160, 16, 6, 0, 0, 0, &r);
	CHECK_EQ(r.x_num, 240);
	vcap_md_region_auto(1920, 1080, 0, 0, 0, 100, 50, &r);
	CHECK_EQ(r.x_num, 100);
	CHECK_EQ(r.y_num, 50);
	r.x_num = 1;
	CHECK(vcap_md_region_check(&r) < 0);
	r.x_num = 2;
	r.size = 8;
	CHECK(vcap_md_region_check(&r) < 0);
	r.x_start = 13;
	r.y_start = 5;
	CHECK_EQ(vcap_md_reg_start(&r), 8 | 5 << 16);
	CHECK_EQ(vcap_md_gau_size(128, 128), 524304);
	CHECK_EQ(vcap_md_evt_size(128), 8192);
	/* sizes and MB rectangles that would wrap 32 bits */
	CHECK(vcap_md_gau_size(0x10000, 0x10000) > 0xffffffffull);
	CHECK(vcap_md_span_ok(0, 128, 128));
	CHECK(vcap_md_span_ok(127, 1, 128));
	CHECK(!vcap_md_span_ok(127, 2, 128));
	CHECK(!vcap_md_span_ok(0, 0x04000001u, 128));	/* (0 + n) * 64 wraps to 64 */
	CHECK(!vcap_md_span_ok(0xffffffffu, 2, 128));

	/* step 17 defaults, read back through the parameter ids */
	memset(ch, 0, sizeof(ch));
	vcap_md_defaults(ch);
	CHECK_EQ(ch[0x140 / 4], 0x73320020);
	CHECK_EQ(ch[0x17c / 4], 0x00800c80);
	CHECK_EQ(vcap_md_param_get(ch, 0, 0, &v), 0); CHECK_EQ(v, 10);	/* time period */
	CHECK_EQ(vcap_md_param_get(ch, 1, 0, &v), 0); CHECK_EQ(v, 32);	/* DxDy */
	CHECK_EQ(vcap_md_param_get(ch, 2, 0, &v), 0); CHECK_EQ(v, 29490);	/* TBG */
	CHECK_EQ(vcap_md_param_get(ch, 3, 0, &v), 0); CHECK_EQ(v, 64);
	CHECK_EQ(vcap_md_param_get(ch, 5, 3, &v), 0); CHECK_EQ(v, 32);	/* alpha */
	CHECK_EQ(vcap_md_param_get(ch, 6, 3, &v), 0); CHECK_EQ(v, 32736);
	CHECK_EQ(vcap_md_param_get(ch, 7, 1, &v), 0); CHECK_EQ(v, 32);	/* init weight */
	CHECK_EQ(vcap_md_param_get(ch, 9, 0, &v), 0); CHECK_EQ(v, 25);	/* TB */
	CHECK_EQ(vcap_md_param_get(ch, 10, 0, &v), 0); CHECK_EQ(v, 25);	/* sigma */
	CHECK_EQ(vcap_md_param_get(ch, 11, 0, &v), 0); CHECK_EQ(v, 9);	/* TG */
	CHECK_EQ(vcap_md_param_get(ch, 12, 0, &v), 0); CHECK_EQ(v, 51);	/* prune */
	CHECK_EQ(vcap_md_param_get(ch, 16, 0, &v), 0); CHECK_EQ(v, 127);	/* texture ratio */
	CHECK_EQ(vcap_md_param_get(ch, 17, 2, &v), 0); CHECK_EQ(v, 50);	/* GM MD2 */
	CHECK_EQ(vcap_td_param_get(ch, 1, &v), 0); CHECK_EQ(v, 30);
	CHECK_EQ(vcap_td_param_get(ch, 4, &v), 0); CHECK_EQ(v, 70);
	/* writes: alpha with 1 - alpha, the split texture threshold, levels apart */
	CHECK_EQ(vcap_md_param_set(ch, 5, 2, 100), 0);
	CHECK_EQ(ch[0x170 / 4], (32768u - 100) << 16 | 100);
	CHECK_EQ(ch[0x150 / 4], 0x7fe00020);
	CHECK_EQ(vcap_md_param_set(ch, 15, 1, 0x5a5), 0);
	CHECK_EQ(ch[0x168 / 4] >> 27, 0x5);
	CHECK_EQ(ch[0x16c / 4] & 0x3f, 0x5a5 >> 5);
	CHECK_EQ(vcap_md_param_get(ch, 15, 1, &v), 0); CHECK_EQ(v, 0x5a5);
	CHECK_EQ(vcap_md_param_get(ch, 17, 1, &v), 0); CHECK_EQ(v, 50);	/* neighbours kept */
	CHECK_EQ(vcap_md_param_set(ch, 4, 0, 3), 0);
	CHECK_EQ(ch[0x14c / 4], 3);
	CHECK(vcap_md_param_set(ch, 4, 0, 4) < 0);
	CHECK(vcap_md_param_set(ch, 0, 0, 16) < 0);
	CHECK(vcap_md_param_set(ch, 18, 0, 0) < 0);
	CHECK(vcap_md_param_set(ch, 5, 4, 0) < 0);
	CHECK_EQ(vcap_td_param_set(ch, 0, 1), 0);
	CHECK_EQ(ch[0x144 / 4], 0x40010a00);
	CHECK_EQ(vcap_td_param_set(ch, 0, 7), 0);	/* not 1: edge */
	CHECK_EQ(ch[0x144 / 4], 0x40000a00);
	CHECK_EQ(vcap_td_param_set(ch, 2, 0x80), 0);
	CHECK_EQ(ch[0x148 / 4], 0x4646801e);

	/* EVT / LVL maps */
	memset(map, 0, sizeof(map));
	vcap_md_map_set(map, 0, 0, 3);
	vcap_md_map_set(map, 17, 1, 2);
	vcap_md_map_set(map, 255, 3, 1);
	CHECK_EQ(map[0], 3);
	CHECK_EQ(map[64 + 4], 2 << 2);			/* MB 17: word 1, bits 3:2 */
	CHECK_EQ(map[3 * 64 + 63], 1 << 6);
	CHECK_EQ(vcap_md_map_get(map, 17, 1), 2);
	CHECK_EQ(vcap_md_map_get(map, 16, 1), 0);
	vcap_md_map_set(map, 17, 1, 0);
	CHECK_EQ(map[64 + 4], 0);
}

static void test_abi(void)
{
	/* NA51103 serves its one structure version */
	CHECK(vcap_ioc_version_ok(VCAP_IOC_VERSION));
	CHECK(!vcap_ioc_version_ok(0x202));
	CHECK(!vcap_ioc_version_ok(0x203));
	/* the ioctl numbers carry the sizes the static asserts pin */
	CHECK_EQ(VCAP_IOC_SIZE(VCAP_IOC_HOST_INIT), 0x130);
	CHECK_EQ(sizeof(struct vcap_ioc_host_t), 0x130);
	CHECK_EQ(offsetof(struct vcap_ioc_host_t, md), 0x10c);
	CHECK_EQ(offsetof(struct vcap_ioc_vi_t, vport), 0x2c);
	CHECK_EQ(offsetof(struct vcap_ioc_vg_info_t, vch), 0x0c);
	CHECK_EQ(offsetof(struct vcap_ioc_host_scaler_rule_t, rule), 0x06);
	CHECK_EQ(offsetof(struct vcap_ioc_md_buf_t, sta), 0x10);
	CHECK_EQ(offsetof(struct vcap_ioc_path_param_t, pid), 0x0c);
	CHECK_EQ(offsetof(struct vcap_ioc_md_info_t, level_pa), NVT_ABI(0x34, 0x40));
	CHECK_EQ(offsetof(struct vcap_ioc_md_info_t, mb_y_size), 0x20);	/* the 64-bit App reads these */
	CHECK_EQ(sizeof(struct vcap_ioc_md_info_t), NVT_ABI(0x64, 0x80));
	CHECK_EQ(sizeof(struct vcap_ioc_md_buf_t), NVT_ABI(0x58, 0x70));
	CHECK_EQ(offsetof(struct vcap_ioc_md_buf_t, event), NVT_ABI(0x1c, 0x20));
	CHECK_EQ(VCAP_IOC_MD_GET_INFO, NVT_ABI(0x80645633, 0x80805633));
	CHECK_EQ(VCAP_IOC_MD_BUFFER_ASSIGN, NVT_ABI(0x40585637, 0x40705637));
	CHECK_EQ(offsetof(struct vcap_input_dev_t, ch), 0x80);
	CHECK_EQ(offsetof(struct vcap_input_dev_t, vi_idx), 0x40);
	CHECK_EQ(sizeof(struct vcap_input_ch_t), 0x4c);
	CHECK_EQ(sizeof(struct vcap_host_pdata), 21 * 4);
}

int main(void)
{
	test_lli();
	test_scaler();
	test_dma();
	test_job();
	test_path_1080p();
	test_path_interlaced();
	test_path_ext();
	test_status();
	test_fps();
	test_vi();
	test_md();
	test_abi();
	TEST_DONE();
}
