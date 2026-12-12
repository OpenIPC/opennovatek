// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_kdrv_vpe: job checks, register values, scaling
 * factors and the link-list encoding. The list is decoded the way the
 * engine (and qemu-bench's nvt-engine model) reads it, into a fake
 * register file, and the registers the model's scale/fill uses are
 * checked.
 */
#include "host.h"
#include "../kdrv_vpe/vpe_drv_logic.h"

static u32 regs[VPE_REG_SIZE / 4];
static unsigned int ll[2 * VPE_LL_ENTRIES];
#define LL_PA		0x04cad000ull

/* the registers at the end of each segment (column) */
static u32 segregs[VPE_MAX_COLS][VPE_REG_SIZE / 4];
static int nsegs;

#define R(off) regs[(off) / 4]
#define S(k, off) segregs[k][(off) / 4]

/*
 * runs a list as the engine does: writes until a NEXT (a column done,
 * continue at its address) or the END; returns the entries the list
 * spans (to the END), -1 on a bad command
 */
static int run_list(const unsigned int *buf, int max, unsigned int *end_id)
{
	int i = 0, steps;

	nsegs = 0;
	for (steps = 0; steps < 4 * max && i < max; steps++) {
		const unsigned int *e = &buf[2 * i];

		switch (e[1] >> 28) {
		case 8:
			CHECK_EQ((e[1] >> 24) & 0xf, 0xf);	/* byte enables */
			CHECK((e[1] & 0x1fff) < VPE_REG_SIZE);
			regs[(e[1] & 0x1ffc) / 4] = e[0];
			i++;
			break;
		case 2: {
			unsigned long long pa = vpe_ll_next_addr(e);

			CHECK_EQ(pa & 15, 0);
			CHECK_EQ(e[0] & 0xf, (unsigned int)nsegs);	/* the column */
			memcpy(segregs[nsegs++], regs, sizeof(regs));
			i = (int)((pa - LL_PA) / 8);
			break;
		}
		case 0:
			memcpy(segregs[nsegs++], regs, sizeof(regs));
			*end_id = e[0] & 0xf;
			return i + 1;
		default:
			CHECK(0);
			return -1;
		}
	}
	return -1;
}

static struct vpe_drv_job_cfg scale_job(void)
{
	struct vpe_drv_job_cfg c;

	memset(&c, 0, sizeof(c));
	c.in.fmt = VPE_DRV_YUV420_SP;
	c.in.y_addr = 0x09600000;
	c.in.bg.w = 1920;
	c.in.bg.h = 1088;
	c.in.crop.w = 1920;
	c.in.crop.h = 1080;
	c.out[0].en = 1;
	c.out[0].fmt = VPE_DRV_YUV420_SP;
	c.out[0].y_addr = 0x09a00000;
	c.out[0].bg.w = 1920;
	c.out[0].bg.h = 1080;
	c.out[0].win.x = 960;
	c.out[0].win.y = 540;
	c.out[0].win.w = 960;
	c.out[0].win.h = 540;
	c.palette[0].pal_y = 0x10;
	c.palette[0].pal_cb = 0x80;
	c.palette[0].pal_cr = 0x80;
	return c;
}

static struct vpe_plan plan;

static void program(const struct vpe_drv_job_cfg *c, unsigned int id)
{
	static struct vpe_prog p;
	unsigned int end_id = 99;
	char msg[128];
	int n, used, k, seen_en = 0;

	memset(regs, 0, sizeof(regs));
	CHECK_EQ(vpe_job_check_plan(c, &plan, msg, sizeof(msg)), 0);
	n = vpe_job_program(c, &plan, &p, 0x1234);
	CHECK(n > 0 && n < VPE_MAX_WRITES);
	CHECK_EQ(p.nseg, plan.n);
	/* the interrupt enable is in the first segment, before the columns */
	for (k = 0; k < p.seg[1]; k++)
		if (p.w[k].off == VPE_INT_EN && p.w[k].val == VPE_INT_LL_END)
			seen_en = 1;
	CHECK(seen_en);
	used = vpe_ll_build(&p, id, ll, VPE_LL_ENTRIES, LL_PA);
	CHECK(used >= n + 1 && used <= n + 1 + 2 * (plan.n - 1));
	CHECK_EQ(run_list(ll, used, &end_id), used);
	CHECK_EQ(nsegs, plan.n);
	CHECK_EQ(end_id, id & 0xf);
	CHECK_EQ(vpe_ll_build(&p, id, ll, n, LL_PA), -1);
}

static void test_scale(void)
{
	struct vpe_drv_job_cfg c = scale_job();
	char msg[128];
	unsigned int step;

	CHECK_EQ(vpe_job_check(&c, msg, sizeof(msg)), 0);
	program(&c, 0x13);

	CHECK_EQ(R(VPE_SRC_CTRL), 4u << 10);		/* NV12: 0x1000 as the NVR's full pictures */
	CHECK_EQ(R(VPE_SRC_SIZE), 1920 | 1088u << 16);
	CHECK_EQ(R(VPE_PROC_SIZE), 1080 | 1920u << 16);	/* the part shown */
	CHECK_EQ(R(VPE_PROC_YSTART), 0);
	CHECK_EQ(R(VPE_DMA_SRC), 0x09600000);
	CHECK_EQ(R(VPE_COL_PROC) & 0xffff, 1920);	/* the model's "stride" */
	CHECK_EQ(R(VPE_DMA_OUT(0)), 0x09a00000);
	CHECK_EQ(R(VPE_RES(0, VPE_RES_DST_SIZE)), 1920 | 1080u << 16);
	CHECK_EQ(R(VPE_RES(0, VPE_RES_COL_SCA_W)), 960);	/* window width */
	CHECK_EQ(R(VPE_RES(0, VPE_RES_SCA_H)), 540);		/* window height */
	CHECK_EQ(R(VPE_RES(0, VPE_RES_COL_OUT)) & 0xffff, 960);	/* x */
	CHECK_EQ(R(VPE_RES(0, VPE_RES_COL_OUT)) >> 16, 960);	/* width */
	CHECK_EQ(R(VPE_RES(0, VPE_RES_OUT_V)) & 0xffff, 540);	/* y */
	CHECK_EQ(R(VPE_RES(0, VPE_RES_OUT_V)) >> 16, 540);
	CHECK_EQ(R(VPE_RES(0, VPE_RES_RLT_V)), 540u << 16);	/* rlt = whole window */
	CHECK_EQ(R(VPE_RES(0, VPE_RES_CTRL)), 0xd | 2u << 11);
	CHECK_EQ(R(VPE_RES(1, VPE_RES_CTRL)), 0);
	CHECK_EQ(R(VPE_PALETTE(0)), 0x808010);
	CHECK_EQ(R(VPE_FUNC_EN), 0);
	/* the vendor's stage order without stages; 0 stalls the engine on silicon */
	CHECK_EQ(R(VPE_PIPE1), 0x00FFFFFFu);
	CHECK_EQ(R(VPE_PIPE2), 0);
	/* the tc crop keeps the whole result; 0 writes nothing on silicon */
	CHECK_EQ(R(VPE_RES(0, VPE_RES_TC_CROP_V)), R(VPE_RES(0, VPE_RES_RLT_V)));
	CHECK_EQ(R(VPE_RES(0, VPE_RES_COL_TC_CROP)), R(VPE_RES(0, VPE_RES_COL_RLT)));
	CHECK(R(VPE_RES(0, VPE_RES_TC_CROP_V)) >> 16 != 0);

	/* 1920 -> 960: step 2.0 (rounded), averaging 2 pixels */
	step = (1919u * 4096 + 479) / 959;
	CHECK_EQ(R(VPE_RES(0, VPE_RES_SCA_STEP)) & 0xffff, step);
	CHECK_EQ(R(VPE_RES(0, VPE_RES_SCA_STEP)) >> 16, (1079u * 4096 + 269) / 539);
	CHECK_EQ(R(VPE_RES(0, VPE_RES_SCA_HFAC)), 0x555 | 0x38u << 16);
	CHECK_EQ(vpe_sca_step(100, 100), 0x1000);
	CHECK_EQ(vpe_sca_step(1, 100), 0x1000);
	CHECK_EQ(vpe_sca_step(64, 128), (63u * 4096 + 63) / 127);	/* upscale < 0x1000 */
	CHECK_EQ(vpe_sca_div(0x1000), 0x1000);
	CHECK_EQ(vpe_sca_div(0x2000), 0x800);
	CHECK_EQ(vpe_sca_div(0x8000), 0x200);
	CHECK_EQ(vpe_sca_h_mask(0x3000), 0x1c);
	CHECK_EQ(vpe_sca_h_mask(0x5000), 0x3e);
	CHECK_EQ(vpe_sca_h_mask(0x7000), 0x7f);
	CHECK_EQ(vpe_sca_h_mask(0x9000), 0xff);
}

static void test_options(void)
{
	struct vpe_drv_job_cfg c = scale_job();
	char msg[128];

	c.in.fmt = VPE_DRV_YUV420_SCE;
	c.in.uv_swap = 1;
	c.in.flip = VPE_DRV_FLIP_H;
	c.in.drt = VPE_DRV_DRT_TV2PC;
	c.in.crop.x = 64;
	c.in.crop.y = 8;
	c.in.crop.w = 1280;
	c.in.crop.h = 720;
	c.out[0].out_bg_sel = 5;
	c.out[0].drt = VPE_DRV_DRT_PC2TV;
	c.out[0].lpf_h[0] = -3;
	c.out[0].lpf_h[3] = 64;
	c.shp.en = 1;
	c.shp.edge_weight_gain = 175;
	c.shp.noise_curve[16] = 35;
	c.mrnr.en = 1;
	c.mrnr.nr_strength_y[1] = 7;
	c.mrnr.nr_strength_c = 3;
	CHECK_EQ(vpe_job_check(&c, msg, sizeof(msg)), 0);
	program(&c, 2);
	/* a SCE source has its chroma swap turned over (silicon): asked for, clear */
	CHECK_EQ(R(VPE_SRC_CTRL), 3u << 10 | 3u << 20 | 1u << 28);
	{
		struct vpe_drv_job_cfg t = c;

		t.in.uv_swap = 0;
		CHECK_EQ(vpe_src_ctrl(&t) >> 24 & 1, 1);
		t.in.fmt = VPE_DRV_YUV420_16X2;	/* the full picture: as asked */
		CHECK_EQ(vpe_src_ctrl(&t) >> 24 & 1, 0);
	}
	CHECK_EQ(R(VPE_PROC_SIZE), 720 | 1280u << 16);
	CHECK_EQ(R(VPE_PROC_YSTART), 8);
	/* H-flipped: the crop's x in the mirrored source, 1920 - 64 - 1280 */
	CHECK_EQ(R(VPE_COL_PROC), 1280 | 576u << 16);
	CHECK_EQ(R(VPE_RES(0, VPE_RES_CTRL)), 0xd | 2u << 8 | 2u << 11 | 5u << 16);
	CHECK_EQ(R(VPE_RES(0, VPE_RES_LPF_H)), 0x3fd);
	CHECK_EQ(R(VPE_RES(0, VPE_RES_LPF_H + 4)), 64u << 16);
	CHECK_EQ(R(VPE_FUNC_EN), VPE_FUNC_SHP | VPE_FUNC_MRNR);
	/* MRNR first, then sharpen; TMNR unused */
	CHECK_EQ(R(VPE_PIPE1), 0x0021FF10u);
	CHECK_EQ(R(VPE_PIPE2), 0x20);
	CHECK_EQ(R(VPE_SHP_EDGE_WEIGHT), 175u << 16);
	CHECK_EQ(R(VPE_SHP_NOISE_CURVE + 16), 35);
	CHECK_EQ(R(VPE_MRNR_NR_STR), 7u << 4 | 3u << 20);

	/*
	 * rotation: the crop in the turned source (clockwise: x = H - (y +
	 * h), y = x, w and h swapped), the source size as it is
	 */
	c = scale_job();
	c.in.rot = VPE_DRV_ROT_CW;
	c.in.crop.h = 512;
	c.out[0].win.w = 256;
	c.out[0].win.h = 960;
	c.out[0].win.x = 0;
	c.out[0].win.y = 0;
	CHECK_EQ(vpe_job_check(&c, msg, sizeof(msg)), 0);
	program(&c, 3);
	CHECK_EQ(R(VPE_SRC_CTRL), 4u << 10 | 2u << 4);
	CHECK_EQ(R(VPE_SRC_SIZE), 1920 | 1088u << 16);
	CHECK_EQ(R(VPE_PROC_SIZE), 1920 | 512u << 16);
	CHECK_EQ(R(VPE_COL_PROC), 512 | 576u << 16);
	CHECK_EQ(R(VPE_RES(0, VPE_RES_SCA_STEP)) & 0xffff, vpe_sca_step(512, 256));
	CHECK_EQ(R(VPE_RES(0, VPE_RES_SCA_STEP)) >> 16, vpe_sca_step(1920, 960));
}

static void test_fill(void)
{
	struct vpe_drv_job_cfg c = scale_job();
	char msg[128];

	c.in.fmt = VPE_DRV_FMT_NONE;
	c.in.y_addr = 0;
	c.palette[0].pal_y = 0x51;
	c.palette[0].pal_cb = 0x5a;
	c.palette[0].pal_cr = 0xf0;
	CHECK_EQ(vpe_job_check(&c, msg, sizeof(msg)), 0);
	program(&c, 4);
	CHECK_EQ(R(VPE_SRC_CTRL) & 0x1c00, 0);		/* the model fills */
	CHECK_EQ(R(VPE_PALETTE(0)), 0xf05a51);
	CHECK_EQ(R(VPE_DMA_SRC), 0);
	CHECK_EQ(R(VPE_SRC_SIZE), 960 | 540u << 16);
	CHECK_EQ(R(VPE_RES(0, VPE_RES_COL_SCA_W)), 960);
	CHECK_EQ(R(VPE_RES(0, VPE_RES_SCA_STEP)), 0x1000 | 0x1000u << 16);
}

static void test_checks(void)
{
	struct vpe_drv_job_cfg c;
	char msg[128];

#define BAD(stmt) do { c = scale_job(); stmt; CHECK_EQ(vpe_job_check(&c, msg, sizeof(msg)), -1); } while (0)
	BAD(c.in.crop.w = 1922);			/* outside */
	BAD(c.in.crop.x = 1);				/* x align 2 */
	BAD(c.in.bg.w = 1928);				/* NV12 width align 16 */
	BAD(c.in.bg.w = 32);				/* < 64 */
	BAD(c.in.y_addr = 0);
	BAD(c.in.fmt = VPE_DRV_Y_SCE);			/* output-only format */
	BAD(c.in.rot = VPE_DRV_ROT_CW; c.in.flip = 1);
	BAD(c.in.fmt = VPE_DRV_YUV422; c.in.uv_swap = 1; c.in.bg.w = 1920);
	/* turned, more than 512 lines are columns of the turned picture */
	c = scale_job();
	c.in.rot = VPE_DRV_ROT_CW;
	c.in.crop.h = 1024;
	c.out[0].win.w = 544;
	c.out[0].win.x = 0;
	CHECK_EQ(vpe_job_check_plan(&c, &plan, msg, sizeof(msg)), 0);
	CHECK_EQ(plan.n, 3);
	BAD(c.in.crop.w = 4096; c.in.bg.w = 4096; c.out[1] = c.out[0]);	/* columns: one output */
	BAD(c.tmnr.en = 1);				/* no motion buffer */
	BAD(c.tmnr.en = 1; c.tmnr.mtn_addr = 0x9000000; c.tmnr.mtn_size = 1 << 20);	/* no reference */
	BAD(c.mask.win[3].en = 1; c.mask.win[3].pal_sel = 8);
	BAD(c.out[0].en = 0);				/* no output */
	BAD(c.out[0].win.x = 962);			/* outside the frame */
	BAD(c.out[0].win.x = 1);			/* x align 2 */
	BAD(c.out[0].win.w = 62);			/* result < 64 */
	BAD(c.out[0].rlt.w = 64; c.out[0].rlt.h = 64; c.out[0].rlt.x = 900);
	BAD(c.out[0].fmt = VPE_DRV_YUV420_16X2);	/* input-only format */
	BAD(c.out[0].fmt = VPE_DRV_YUV420_SCE; c.out[0].win.x = 962);	/* x align 32 */
	BAD(c.out[0].bg.w = 1928);			/* NV12 frame width align 16 */
	BAD(c.out[0].out_bg_sel = 8);
	BAD(c.out[0].y_addr = 0);
	BAD(c.out[0].sca_crop.w = 1922; c.out[0].sca_crop.h = 2);
#undef BAD
	c = scale_job();
	c.out[1] = c.out[0];
	c.out[1].win.x = 0;
	CHECK_EQ(vpe_job_check(&c, msg, sizeof(msg)), 0);
	program(&c, 5);
	CHECK_EQ(R(VPE_RES(1, VPE_RES_CTRL)), 0xd | 2u << 11);
	CHECK_EQ(R(VPE_RES(1, VPE_RES_COL_OUT)), 960u << 16);
	CHECK_EQ(R(VPE_DMA_OUT(1)), 0x09a00000);
}

static void test_ll(void)
{
	unsigned int e[2];

	vpe_ll_write(e, 0x50c, 0x12345678);
	CHECK_EQ(e[0], 0x12345678);
	CHECK_EQ(e[1], 0x8f00050c);
	vpe_ll_end(e, 0x17);
	CHECK_EQ(e[0], 7);
	CHECK_EQ(e[1], 0);
	vpe_ll_next(e, 0x123456780ull, 3);
	CHECK_EQ(e[1] >> 28, 2);
	CHECK_EQ(vpe_ll_next_addr(e), 0x123456780ull);
	CHECK_EQ(e[0] & 0xf, 3);
	CHECK_EQ(vpe_src_fmt_reg(VPE_DRV_YUV422), 0);
	CHECK_EQ(vpe_src_fmt_reg(VPE_DRV_YUV420_16X2), 7);
	CHECK_EQ(vpe_src_fmt_reg(VPE_DRV_Y_SCE), -1);
	CHECK_EQ(vpe_dst_fmt_reg(VPE_DRV_YUV420_HEVC), 5);
	CHECK_EQ(vpe_dst_fmt_reg(VPE_DRV_YUV420_16X2), -1);
	CHECK_EQ(VPE_ARRAY_SIZE(vpe_src_align_tab), 4);
	CHECK_EQ(VPE_ARRAY_SIZE(vpe_dst_align_tab), 5);
}

/* a 3840-wide source halved into a 1920 window: columns */
static void test_columns(void)
{
	struct vpe_drv_job_cfg c = scale_job();
	unsigned int step = vpe_sca_step(3840, 1920), covered = 0;
	int k;

	c.in.bg.w = 3840;
	c.in.bg.h = 2160;
	c.in.crop.w = 3840;
	c.in.crop.h = 2160;
	c.out[0].win.x = 0;
	c.out[0].win.y = 0;
	c.out[0].win.w = 1920;
	c.out[0].win.h = 1080;
	program(&c, 6);
	CHECK(plan.n >= 2);
	CHECK_EQ(R(VPE_PROC_SIZE), 2160 | 3840u << 16);	/* all columns */
	for (k = 0; k < plan.n; k++) {
		const struct vpe_col *col = &plan.col[k];
		unsigned int s0 = (unsigned int)(((unsigned long long)col->o0 * step) >> 12);
		unsigned int s1 = (unsigned int)(((unsigned long long)(col->o0 + col->ow - 1) * step +
						  0xfff) >> 12);

		/* the column holds the source its window part maps to, within 2048 */
		CHECK(col->sw <= VPE_COL_MAX_W);
		CHECK(col->s0 <= s0 && col->s0 + col->sw > s1);
		CHECK_EQ(col->s0 % 8, 0);
		CHECK_EQ(col->o0, covered);
		CHECK_EQ(col->o0 % 16, 0);
		covered += col->ow;
		CHECK_EQ(col->s0 + col->k0, s0);
		CHECK(col->k0 + col->kw <= col->sw);
		CHECK_EQ(col->phase, (unsigned long long)col->o0 * step - ((unsigned long long)s0 << 12));
		CHECK(col->phase < 0x1000);
		/* the column registers of its segment */
		CHECK_EQ(S(k, VPE_COL_PROC), col->sw | (unsigned int)col->s0 << 16);
		CHECK_EQ(S(k, VPE_COL_X), col->s0);
		CHECK_EQ(S(k, VPE_RES(0, VPE_RES_COL_SCA_W)), col->ow);
		CHECK_EQ(S(k, VPE_RES(0, VPE_RES_COL_OUT)), col->o0 | (unsigned int)col->ow << 16);
		CHECK_EQ(S(k, VPE_RES(0, VPE_RES_COL_RLT)), (unsigned int)col->ow << 16);
		CHECK_EQ(S(k, VPE_RES(0, VPE_RES_COL_SCA_FAC)), col->phase);
		CHECK_EQ(S(k, VPE_RES(0, VPE_RES_COL_SCA_CROP)), col->k0 | (unsigned int)col->kw << 16);
		/* the global registers do not change between columns */
		CHECK_EQ(S(k, VPE_RES(0, VPE_RES_SCA_STEP)), S(0, VPE_RES(0, VPE_RES_SCA_STEP)));
	}
	CHECK_EQ(covered, 1920);
	CHECK_EQ(plan.col[plan.n - 1].s0 + plan.col[plan.n - 1].sw, 3840);

	/* a hole across a column edge is cut per column */
	c.out[0].pip.x = plan.col[1].o0 - 32;
	c.out[0].pip.y = 100;
	c.out[0].pip.w = 64;
	c.out[0].pip.h = 64;
	program(&c, 7);
	CHECK_EQ(S(0, VPE_RES(0, VPE_RES_COL_PIP)), (plan.col[1].o0 - 32 - plan.col[0].o0) | 32u << 16);
	CHECK_EQ(S(1, VPE_RES(0, VPE_RES_COL_PIP)), 32u << 16);
	CHECK_EQ(plan.n > 2 ? S(2, VPE_RES(0, VPE_RES_COL_PIP)) : 0, 0);

	/* an 8192-wide fill splits too, without a source */
	c = scale_job();
	c.in.fmt = VPE_DRV_FMT_NONE;
	c.out[0].bg.w = 8192;
	c.out[0].bg.h = 64;
	c.out[0].win.x = 0;
	c.out[0].win.y = 0;
	c.out[0].win.w = 8192;
	c.out[0].win.h = 64;
	program(&c, 8);
	CHECK_EQ(plan.n, 4);
	CHECK_EQ(S(3, VPE_COL_PROC), 2048 | 6144u << 16);

	/* a 4K source to two outputs, or into a scaler crop: refused */
	c = scale_job();
	c.in.bg.w = c.in.crop.w = 3840;
	c.out[0].sca_crop.w = 1920;
	c.out[0].sca_crop.h = 1080;
	{
		char msg[128];

		CHECK_EQ(vpe_job_check(&c, msg, sizeof(msg)), -1);
	}
}

static void test_tmnr(void)
{
	struct vpe_drv_job_cfg c = scale_job();
	char msg[128];

	c.tmnr.en = 1;
	c.tmnr.mtn_addr = 0x09f00000;
	c.tmnr.mtn_size = vpe_tmnr_mtn_size(1080, 1);
	CHECK_EQ(c.tmnr.mtn_size, 135 * 32);
	c.tmnr.refr_addr = 0x09700000;
	c.tmnr.luma_en = 1;
	c.tmnr.chroma_en = 1;
	c.tmnr.nr_str_y_3d = 0x11;
	c.tmnr.nr_str_c_3d = 0x22;
	c.tmnr.nr_str_y_2d = 0x33;
	c.tmnr.nr_str_c_2d = 0x44;
	c.tmnr.blur_str_y = 2;
	c.tmnr.tsupp_th_y = 3;
	c.tmnr.tsupp_th_c = 4;
	c.tmnr.mtn_th_y[1] = 9;
	c.tmnr.y_base[7] = 0x1234;
	c.tmnr.y_std[7] = 0x5678;
	c.tmnr.y_coefa[0] = 16;
	c.tmnr.y_coefb[0] = 0x3fc0;
	c.tmnr.cr_std[2] = 77;
	c.tmnr.lut_c_3d[3] = 127;
	c.tmnr.fcs_en = 1;
	c.tmnr.fcs_str = 5;
	c.tmnr.fcs_th = 200;
	c.tmnr.map_en = 1;
	c.tmnr.map_ch = 2;
	c.tmnr.dither_en = 1;
	c.tmnr.dither_y = 2;
	c.tmnr.ycc_comp_mode = 1;
	program(&c, 9);
	CHECK_EQ(R(VPE_FUNC_EN), VPE_FUNC_TMNR);
	CHECK_EQ(R(VPE_SRC_CTRL), 4u << 10 | 1u << 2 | 1u << 18 | 2u << 29);	/* ref read, map */
	CHECK_EQ(R(VPE_TMNR_CTRL), 3 | 2u << 6 | 3u << 8 | 4u << 12 | 1u << 16 | 0x28u << 24);
	CHECK_EQ(R(VPE_TMNR_MTN_TH), 9u << 8);
	CHECK_EQ(R(VPE_TMNR_NR_STR), 0x44332211);
	CHECK_EQ(R(VPE_TMNR_Y_MODEL(7)), 0x56781234);
	CHECK_EQ(R(VPE_TMNR_Y_MODEL(0) + 4), 16 | 0x3fc0u << 16);
	CHECK_EQ(R(VPE_TMNR_CR_MODEL(2)), 77u << 16);
	CHECK_EQ(R(VPE_TMNR_LUT_C_3D), 127u << 24);
	CHECK_EQ(R(VPE_TMNR_FCS), 1 | 5u << 4 | 200u << 8);
	CHECK_EQ(R(VPE_TMNR_DITHER), 1u << 4 | 2u << 5);
	CHECK_EQ(R(VPE_TMNR_REF_CTRL), 1u << 3);
	CHECK_EQ(R(VPE_TMNR_REFR_SIZE), 1920 | 1080u << 16);
	CHECK_EQ(R(VPE_DMA_TMNR_REFR), 0x09700000);
	CHECK_EQ(R(VPE_DMA_TMNR_REFW), 0);
	CHECK_EQ(R(VPE_DMA_TMNR_MTN_R), 0x09f00000);
	CHECK_EQ(R(VPE_DMA_TMNR_MTN_W), 0x09f00000);
	CHECK_EQ(R(VPE_COL_TMNR_REF_X), 0);
	CHECK_EQ(R(VPE_TMNR_YCC_QTBL), 0x75614e3a);
	CHECK_EQ(R(VPE_TMNR_YCC_QTBL + 16), 0x13100f0e);

	/* first frame: the source is the reference */
	c.tmnr.refr_addr = 0;
	c.tmnr.src_as_ref = 1;
	c.tmnr.out_spec_filter = 3;
	program(&c, 10);
	CHECK_EQ(R(VPE_SRC_CTRL) & 5, 0);
	CHECK_EQ(R(VPE_DMA_TMNR_REFR), 0x09600000);
	CHECK_EQ(R(VPE_TMNR_REF_CTRL), 1 | 3u << 1 | 1u << 3);

	/* reference write, compressed (SCE) */
	c.tmnr.src_as_ref = 0;
	c.tmnr.refr_addr = 0x09700000;
	c.tmnr.refw_en = 1;
	c.tmnr.refw_addr = 0x09800000;
	c.tmnr.ref_compress = 1;
	program(&c, 11);
	CHECK_EQ(R(VPE_SRC_CTRL) & 0xc5, 0xc5);
	CHECK_EQ(R(VPE_DMA_TMNR_REFW), 0x09800000);

	/* with columns: the motion buffer is per column */
	c.in.bg.w = c.in.crop.w = 3840;
	c.out[0].win.x = 0;
	c.out[0].win.w = 1920;
	CHECK_EQ(vpe_job_check(&c, msg, sizeof(msg)), -1);	/* too small for 2+ columns */
	c.tmnr.mtn_size = vpe_tmnr_mtn_size(1080, 4);
	program(&c, 12);
	CHECK(plan.n >= 2);
	CHECK_EQ(S(1, VPE_DMA_TMNR_MTN_R), 0x09f00000 + 135 * 32);
	CHECK_EQ(S(1, VPE_COL_TMNR_REF_X), plan.col[1].s0 | (unsigned int)plan.col[1].s0 << 16);
	CHECK_EQ(S(1, VPE_COL_TMNR_REFW_CROP), (unsigned int)plan.col[1].sw << 16 | 1u << 31);
}

static void test_mask(void)
{
	struct vpe_drv_job_cfg c = scale_job();

	c.mask.mosaic_blk_w = 16;
	c.mask.mosaic_blk_h = 8;
	c.mask.win[2].en = 1;
	c.mask.win[2].mosaic_en = 1;
	c.mask.win[2].pal_sel = 5;
	c.mask.win[2].area = 1;
	c.mask.win[2].alpha = 64;
	c.mask.win[2].line[1].a = -100;
	c.mask.win[2].line[1].b = 50;
	c.mask.win[2].line[1].c = -12345;
	c.mask.win[2].line[1].outside = 1;
	program(&c, 13);
	CHECK_EQ(R(VPE_FUNC_EN), 4u << 8);
	CHECK_EQ(R(VPE_MASK_MOSAIC), 16u << 16 | 8u << 24);
	CHECK_EQ(R(VPE_MASK_WIN(2)), 1 | 5u << 4 | 1u << 8 | 192u << 16);
	CHECK_EQ(R(VPE_MASK_LINE(2, 1)), 0xff9c | 50u << 16);
	CHECK_EQ(R(VPE_MASK_LINE(2, 1) + 4), ((unsigned int)-12345 & 0x3fffffff) | 1u << 30);
	CHECK_EQ(R(VPE_MASK_WIN(0)), 0);
}

int main(void)
{
	test_columns();
	test_tmnr();
	test_mask();
	test_scale();
	test_options();
	test_fill();
	test_checks();
	test_ll();
	TEST_DONE();
}
