// SPDX-License-Identifier: GPL-2.0
/*
 * vpe321_selftest: drives kdrv_vpe321_get/trigger (open_vpe321_drv or the
 * vendor's vpe321_drv) with a deterministic series of jobs (../vpe321_gen.h,
 * the host test's generator) and prints each job's columns and status. Under
 * qemu-bench with -global nvt-engine.trace=on -d unimp -D TRACE the engine
 * logs every command of every list, and the index of each list is written
 * to 0xFE2B0000 (unmodelled, so logged too): ../vpe321_mkref.py turns that
 * into the reference vpe321_test.c compares the open driver against.
 *   insmod vpe321_selftest.ko n=200 seed=1 kind=3 jobs=1
 * kind bit 0: plain scaling, bit 1: features (TMNR, MRNR, sharpen, MD,
 * masks, edge smooth), bit 2: fuzz (random bytes in the parameter blocks),
 * bit 3: wide pictures (columns). The module stays loaded: rmmod it.
 *
 * pixels=1 runs pixel checks instead (needs qemu-bench's VPE321 model,
 * nvt-engine work=vpe321): source patterns in the boards' media area (past
 * Linux's mem=), jobs through kdrv_vpe321_trigger (1:1, down, up, NV12,
 * a result region inside a window inside a frame with the background, a
 * hole, a 2560-wide picture in two columns), and the outputs read back:
 *   vpe321_selftest: N checks, M failed
 * pixels=2 (or 3: both) checks the model's pre-scaler work the same way:
 * rotation, flips and masks (inside, outside, outline, alpha, mosaic)
 * pixel for pixel, TMNR (toward the reference, its result written, off
 * out of the pipe), sharpening (in and out of the pipe), edge smoothing,
 * MRNR and the output's range conversion by their effect; tiled sources
 * (YUV422 / YUV420 MB, the H.265 decoder's 16x2) and a YUV422 MB copy
 * pixel for pixel, the default bitmap mask, motion detection (the event
 * map, a changed window, the scene-change status).
 */
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/io.h>
#include <linux/completion.h>
#include <linux/delay.h>
#include <kdrv_videoprocess/vpe321_drv.h>

static int dumpregs, pixels;
module_param(pixels, int, 0444);
module_param(dumpregs, int, 0444);
static int n = 100, seed = 1, kind = 1, jobs = 1, marker = 1;
module_param(n, int, 0444);
module_param(seed, int, 0444);
module_param(kind, int, 0444);
module_param(jobs, int, 0444);
module_param(marker, int, 0444);
MODULE_LICENSE("GPL");

#define GEN_ZALLOC(n) kzalloc(n, GFP_KERNEL)
#define GEN_FREE(p) kfree(p)
#define GEN_PRINT(...) pr_cont(__VA_ARGS__)
#include <vpe321_gen.h>

static DECLARE_COMPLETION(done);
static void cb(void *param) { complete(&done); }

/* ---- pixel checks ---- */

/* the test buffers: 24 MiB of the media area (not Linux's) from pa */
static ulong pa = 0x07000000;
module_param(pa, ulong, 0444);
MODULE_PARM_DESC(pa, "physical base of the 24 MiB of test buffers (the media area)");
#define PX_SRC		((u32)pa)
#define PX_DST		((u32)pa + 0x01000000u)
#define PX_SIZE		0x00800000u
#define PX_DST_INIT	0x11

static int px_checks, px_failed;
static u8 __iomem *px_src, *px_dst;

static void px_check(bool ok, const char *what, int a, int b, int c)
{
	px_checks++;
	if (!ok && px_failed++ < 20)
		pr_err("vpe321_selftest: FAIL %s (%d %d %d)\n", what, a, b, c);
}

/* the patterns: Y rises with x, Cb with y, Cr fixed */
static u8 pat_y(int x, int y) { return (x >> 2) + (y >> 3); }
static u8 pat_cb(int x, int y) { return y * 2; }
#define PAT_CR	0x80

/*
 * nv12: a 4:2:0 source, its chroma pairs Cr first as NA51068 holds HDAL's
 * YUV420 (NV21: the NT9832x SDK's vendor_common.h); else packed 4:2:2
 */
static void fill_src(int w, int h, bool nv12)
{
	int x, y;

	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			if (nv12) {
				writeb(pat_y(x, y), px_src + y * w + x);
				if (!(y & 1))
					writeb(x & 1 ? pat_cb(x & ~1, y) : PAT_CR,
					       px_src + w * h + (y / 2) * w + x);
			} else {
				writeb(pat_y(x, y), px_src + (y * w + x) * 2 + 1);
				writeb(x & 1 ? PAT_CR : pat_cb(x & ~1, y),
				       px_src + (y * w + (x & ~1)) * 2 + (x & 1 ? 2 : 0));
			}
		}
}

static u8 dst_y(int fw, int x, int y, bool nv12)
{
	return nv12 ? readb(px_dst + y * fw + x) : readb(px_dst + (y * fw + x) * 2 + 1);
}

static u8 dst_cb(int fw, int fh, int x, int y, bool nv12)
{
	x &= ~1;
	return nv12 ? readb(px_dst + fw * fh + (y / 2) * fw + x + 1) :	/* NV21 */
		readb(px_dst + (y * fw + x) * 2);
}

struct px_job {
	const char *name;
	int sw, sh, ix, iy, iw, ih;	/* source frame, window */
	bool snv12, dnv12;
	int fw, fh, ox, oy, ow, oh;	/* frame, window */
	int rx, ry, rw, rh;		/* result in the window */
	int hx, hy, hw, hh;		/* hole in the window */
	int bg;				/* palette entry */
};

static int px_run(const struct px_job *t)
{
	static struct vpe321_config_s c;
	static struct vpe321_job_list_s jl;
	struct glb_img_info_s *g = &c.glb_img_info;
	struct out_img_info_s *o = &c.out_img_info[0];
	struct res_dim_info_s *m = &o->res_dim_info;
	int x, y, k, bad = 0, ybad = 0, cbad = 0, bgbad = 0, outbad = 0, holebad = 0;
	int ncol;

	memset(&c, 0, sizeof(c));
	memset_io(px_dst, PX_DST_INIT, t->fw * t->fh * 2);
	fill_src(t->sw, t->sh, t->snv12);
	g->src_type = t->snv12 ? SRC_TYPE_YUV420 : SRC_TYPE_YUV422;
	g->src_width = t->sw;
	g->src_height = t->sh;
	g->src_in_x = t->ix;
	g->src_in_y = t->iy;
	g->src_in_w = t->iw;
	g->src_in_h = t->ih;
	g->src_addr = PX_SRC;
	o->out_dup_num = 1;
	o->out_dup_info[0].des_type = t->dnv12 ? DES_TYPE_YUV420 : DES_TYPE_YUV422;
	o->out_dup_info[0].out_addr = PX_DST;
	m->des_width = t->fw;
	m->des_height = t->fh;
	m->des_out_x = t->ox;
	m->des_out_y = t->oy;
	m->des_out_w = t->ow;
	m->des_out_h = t->oh;
	m->des_rlt_x = t->rx;
	m->des_rlt_y = t->ry;
	m->des_rlt_w = t->rw;
	m->des_rlt_h = t->rh;
	m->hole_x = t->hx;
	m->hole_y = t->hy;
	m->hole_w = t->hw;
	m->hole_h = t->hh;
	o->out_bg_sel = t->bg;
	for (k = 0; k < 8; k++) {
		c.palette[k].pal_y = 0x20 + k;
		c.palette[k].pal_cb = 0x40 + k;
		c.palette[k].pal_cr = 0x60 + k;
	}
	c.pipe_mode.mode = PIPE_NULL;
	c.md_param.md_win_size = 16;
	c.tmnr_glb_param.param.ne_blk_sample_step = 1;
	columns(&c, kdrv_vpe321_get);
	ncol = c.col_info.col_num + 1;
	VOS_INIT_LIST_HEAD(&jl.job_list);
	jl.callback = cb;
	jl.job_num = 1;
	vos_list_add_tail(&c.config_list, &jl.job_list);
	reinit_completion(&done);
	kdrv_vpe321_trigger(0, &jl);
	if (!wait_for_completion_timeout(&done, HZ)) {
		px_check(false, t->name, -1, 0, 0);
		return -1;
	}
	px_check(c.job_status == STATUS_DONE, t->name, c.job_status, ncol, 0);
	for (y = 0; y < t->fh; y++)
		for (x = 0; x < t->fw; x++) {
			bool in_o = x >= t->ox && x < t->ox + t->ow && y >= t->oy && y < t->oy + t->oh;
			int wx = x - t->ox - t->rx, wy = y - t->oy - t->ry;
			bool in_r = in_o && wx >= 0 && wx < t->rw && wy >= 0 && wy < t->rh;
			/* the hole is placed in the window, like the result */
			bool in_h = in_o && t->hw && x - t->ox >= t->hx &&
				    x - t->ox < t->hx + t->hw && y - t->oy >= t->hy &&
				    y - t->oy < t->hy + t->hh;
			u8 v = dst_y(t->fw, x, y, t->dnv12);

			if (!in_o) {
				outbad += v != PX_DST_INIT;
			} else if (in_h) {
				holebad += v != PX_DST_INIT;
			} else if (!in_r) {
				bgbad += v != 0x20 + t->bg;
			} else {
				/* nearest neighbour; columns may shift by a pixel or two */
				int sx = t->ix + wx * t->iw / t->rw, sy = t->iy + wy * t->ih / t->rh;
				int d = (int)v - pat_y(sx, sy), dc;

				ybad += d < -2 || d > 2;
				if (!(x & 1) && (!t->dnv12 || !(y & 1))) {
					dc = (int)dst_cb(t->fw, t->fh, x, y, t->dnv12) -
					     pat_cb(sx & ~1, t->snv12 ? sy & ~1 : sy);
					cbad += dc < -4 || dc > 4;
				}
			}
		}
	bad = outbad + holebad + bgbad + ybad + cbad;
	px_check(!outbad, "outside the window written", outbad, 0, 0);
	px_check(!holebad, "hole written", holebad, 0, 0);
	px_check(!bgbad, "background", bgbad, 0, 0);
	px_check(!ybad, "Y", ybad, 0, 0);
	px_check(!cbad, "Cb", cbad, 0, 0);
	pr_info("vpe321_selftest: %s: %d column(s), %d bad pixels\n", t->name, ncol, bad);
	return 0;
}

static const struct px_job px_jobs[] = {
	{ "copy 1:1", 128, 64, 16, 8, 64, 32, false, false, 128, 64, 32, 16, 64, 32, 0, 0, 64, 32 },
	{ "down 2:1", 256, 128, 0, 0, 256, 128, false, false, 128, 64, 0, 0, 128, 64, 0, 0, 128, 64 },
	{ "up 1:2", 64, 32, 0, 0, 64, 32, false, false, 128, 64, 0, 0, 128, 64, 0, 0, 128, 64 },
	{ "NV12 down", 256, 128, 0, 0, 256, 128, true, true, 160, 96, 16, 16, 128, 64, 0, 0, 128, 64 },
	{ "NV12 to 4:2:2", 128, 64, 0, 0, 128, 64, true, false, 128, 64, 0, 0, 128, 64, 0, 0, 128, 64 },
	{ "window and background", 320, 160, 32, 16, 256, 128, false, false, 320, 192, 64, 32, 192, 128,
	  32, 16, 128, 96, 0, 0, 0, 0, 3 },
	{ "hole", 256, 128, 0, 0, 256, 128, false, false, 320, 160, 32, 16, 256, 128, 32, 16, 192, 96,
	  64, 32, 64, 32, 2 },
	{ "two columns", 2560, 64, 0, 0, 2560, 64, false, false, 1280, 32, 0, 0, 1280, 32, 0, 0, 1280, 32 },
};

/*
 * The pre-scaler work (pixels=2; qemu-bench's nvt-vpe-pix.c.inc, its
 * docs/novatek.md "VPE pixel work"): a 128x64 source, a 64x32 part of it
 * (or the part turned) 1:1 into a frame of its size. Rotation, flips and
 * masks pixel for pixel against the definitions; TMNR, the pipe,
 * sharpening, edge smoothing and MRNR by their effect.
 */
#define F_SW		128
#define F_SH		64
#define F_IX		16
#define F_IY		8
#define F_IW		64
#define F_IH		32
#define PX_REF		((u32)pa + 0x00400000u)
#define PX_REFW		((u32)pa + 0x00600000u)
#define PX_MTN		((u32)pa + 0x00700000u)

static u8 f_y(int x, int y) { return (x * 5 + y * 3 + ((x * y) & 7)) & 0xff; }
static u8 f_cb(int x, int y) { return ((x & ~1) * 7 + y * 11) & 0xff; }
static u8 f_cr(int x, int y) { return ((x & ~1) * 3 + y * 13 + 64) & 0xff; }

/* the source (4:2:2), from per-pixel functions */
static void f_fill(u8 (*fy)(int, int))
{
	int x, y;

	for (y = 0; y < F_SH; y++)
		for (x = 0; x < F_SW; x++) {
			writeb(fy(x, y), px_src + (y * F_SW + x) * 2 + 1);
			writeb(x & 1 ? f_cr(x, y) : f_cb(x, y),
			       px_src + (y * F_SW + (x & ~1)) * 2 + (x & 1 ? 2 : 0));
		}
}

/* (Y, Cb, Cr) of source pixel (x, y) */
static void f_src(int x, int y, u8 *p)
{
	p[0] = readb(px_src + (y * F_SW + x) * 2 + 1);
	p[1] = readb(px_src + (y * F_SW + (x & ~1)) * 2);
	p[2] = readb(px_src + (y * F_SW + (x & ~1)) * 2 + 2);
}

static struct vpe321_config_s fc;
static int f_ow, f_oh;		/* the output frame (= window = result) */

static void f_job(int rot, u32 func)
{
	struct glb_img_info_s *g = &fc.glb_img_info;
	struct out_img_info_s *o = &fc.out_img_info[0];
	struct res_dim_info_s *m = &o->res_dim_info;
	int k;

	memset(&fc, 0, sizeof(fc));
	g->src_type = SRC_TYPE_YUV422;
	g->rotation = rot;
	g->src_width = F_SW;
	g->src_height = F_SH;
	g->src_in_x = F_IX;
	g->src_in_y = F_IY;
	g->src_in_w = F_IW;
	g->src_in_h = F_IH;
	g->src_addr = PX_SRC;
	f_ow = rot == ROTATION_ROT_CLOCKWISE || rot == ROTATION_ROT_COUNTERCLOCKWISE ? F_IH : F_IW;
	f_oh = f_ow == F_IW ? F_IH : F_IW;
	o->out_dup_num = 1;
	o->out_dup_info[0].des_type = DES_TYPE_YUV422;
	o->out_dup_info[0].out_addr = PX_DST;
	m->des_width = m->des_out_w = m->des_rlt_w = f_ow;
	m->des_height = m->des_out_h = m->des_rlt_h = f_oh;
	for (k = 0; k < 8; k++) {
		fc.palette[k].pal_y = 0x20 + k;
		fc.palette[k].pal_cb = 0x40 + k;
		fc.palette[k].pal_cr = 0x60 + k;
	}
	fc.func_mode = func;
	fc.pipe_mode.mode = PIPE_MRNR_TMNR_SHP;
	fc.md_param.md_win_size = 16;
	fc.tmnr_glb_param.param.ne_blk_sample_step = 1;
	/* the vendor's IQ defaults would sharpen: off unless a check sets them */
}

static int f_run(void)
{
	static struct vpe321_job_list_s jl;

	memset_io(px_dst, PX_DST_INIT, f_ow * f_oh * 2);
	columns(&fc, kdrv_vpe321_get);
	VOS_INIT_LIST_HEAD(&jl.job_list);
	jl.callback = cb;
	jl.job_num = 1;
	vos_list_add_tail(&fc.config_list, &jl.job_list);
	reinit_completion(&done);
	kdrv_vpe321_trigger(0, &jl);
	if (!wait_for_completion_timeout(&done, HZ) || fc.job_status != STATUS_DONE)
		return -1;
	return 0;
}

/* (Y, Cb or Cr by x) of output pixel (x, y), 4:2:2 */
static void f_out(int x, int y, u8 *p)
{
	p[0] = readb(px_dst + (y * f_ow + x) * 2 + 1);
	p[1] = readb(px_dst + (y * f_ow + (x & ~1)) * 2 + (x & 1 ? 2 : 0));
}

/*
 * Output pixels that differ from want(x, y): Y, and the chroma byte the
 * pixel carries (Cb at even x, Cr at odd: VPE321 takes each from its own
 * pixel).
 */
static int f_diff(void (*want)(int x, int y, u8 *p))
{
	int x, y, bad = 0;
	u8 p[3], q[2];

	for (y = 0; y < f_oh; y++)
		for (x = 0; x < f_ow; x++) {
			want(x, y, p);
			f_out(x, y, q);
			bad += q[0] != p[0] || q[1] != p[x & 1 ? 2 : 1];
		}
	if (bad)
		pr_err("vpe321_selftest: %d pixels differ\n", bad);
	return bad;
}

/* the part turned clockwise / counter-clockwise, flipped */
static void w_cw(int x, int y, u8 *p) { f_src(F_IX + y, F_IY + F_IH - 1 - x, p); }
static void w_ccw(int x, int y, u8 *p) { f_src(F_IX + F_IW - 1 - y, F_IY + x, p); }
static void w_h(int x, int y, u8 *p) { f_src(F_IX + F_IW - 1 - x, F_IY + y, p); }
static void w_v(int x, int y, u8 *p) { f_src(F_IX + x, F_IY + F_IH - 1 - y, p); }

/* masks: [M_X0, M_X1) x [M_Y0, M_Y1) of the source */
#define M_X0	24
#define M_Y0	12
#define M_X1	56
#define M_Y1	28
static int m_area, m_alpha, m_mosaic;

static bool m_in(int x, int y)
{
	return x >= M_X0 && x < M_X1 && y >= M_Y0 && y < M_Y1;
}

static void w_mask(int x, int y, u8 *p)
{
	int sx = F_IX + x, sy = F_IY + y, k;
	bool in = m_in(sx, sy), hit;
	u8 m[3] = { 0x21, 0x41, 0x61 };		/* palette 1 */

	f_src(sx, sy, p);
	hit = m_area == 1 ? !in : m_area == 2 ? in && (!m_in(sx - 1, sy) ||
		!m_in(sx + 1, sy) || !m_in(sx, sy - 1) || !m_in(sx, sy + 1)) : in;
	if (!hit)
		return;
	if (m_mosaic) {		/* 4x4 blocks on the source's grid: their means */
		unsigned int s[3] = { 0, 0, 0 };
		int i, j;
		u8 q[3];

		for (j = 0; j < 4; j++)
			for (i = 0; i < 4; i++) {
				f_src(sx / 4 * 4 + i, sy / 4 * 4 + j, q);
				for (k = 0; k < 3; k++)
					s[k] += q[k];
			}
		for (k = 0; k < 3; k++)
			m[k] = (s[k] + 8) / 16;
	}
	for (k = 0; k < 3; k++)
		p[k] = (m[k] * m_alpha + p[k] * (256 - m_alpha) + 128) >> 8;
}

static void f_mask(int area, int alpha, int mosaic)
{
	static const int pt[4][2] = { { M_X0, M_Y0 }, { M_X1, M_Y0 },
				      { M_X1, M_Y1 }, { M_X0, M_Y1 } };
	struct mask_num_s *w = &fc.mask_param.mask_num[0];
	int i;

	f_job(ROTATION_ROT_BYPASS, 0);
	fc.mask_param.mask_en = 1;
	fc.mask_param.mosaic_blkw = 4;
	fc.mask_param.mosaic_blkh = 4;
	w->mask_did = mosaic;
	w->mask_pal_sel = 1;
	w->mask_line_hit_op = area;
	w->mask_alpha = 256 - alpha;	/* what kflow_vpe gives vpe321_drv (the vendor's) */
	for (i = 0; i < 4; i++) {	/* kflow_vpe's lines, clockwise */
		const int *a = pt[i], *b = pt[(i + 1) & 3];

		w->mask_line[i].mask_line_coeffa = (u16)(a[1] - b[1]);
		w->mask_line[i].mask_line_coeffb = (u16)(b[0] - a[0]);
		w->mask_line[i].mask_line_coeffc = (u32)(a[0] * b[1] - a[1] * b[0]) & 0x3fffffff;
		w->mask_line[i].mask_line_comp = area == 1;
	}
	m_area = area;
	m_alpha = alpha;
	m_mosaic = mosaic;
}

/* output luma at (x, y) */
static int f_oy(int x, int y)
{
	return readb(px_dst + (y * f_ow + x) * 2 + 1);
}

static void f_tmnr(int str, bool pipe_null)
{
	struct tmnr_param_t *t = &fc.tmnr_glb_param.param;

	f_job(ROTATION_ROT_BYPASS, FUNC_TMNR_EN | FUNC_TMNR_RLT_EN);
	if (pipe_null)
		fc.pipe_mode.mode = PIPE_NULL;
	t->luma_dn_en = 1;
	t->motion_level_th_y_k1 = 20;
	t->motion_level_th_y_k2 = 30;
	t->nr_str_y_3d = str;
	t->refr_width = t->refw_width = F_IW;
	t->refr_height = t->refw_height = F_IH;
	fc.tmnr_glb_param.dma.refr_addr = PX_REF;
	fc.tmnr_glb_param.dma.refw_addr = PX_REFW;
	fc.tmnr_glb_param.dma.tmnr_motr_addr = PX_MTN;
	fc.tmnr_glb_param.dma.tmnr_motw_addr = PX_MTN;
}

static u8 f_flat110(int x, int y) { return 110; }
static u8 f_edge(int x, int y) { return x < F_IX + 32 ? 60 : 160; }
static u8 f_noise(int x, int y) { return 100 + ((x + y) & 1 ? 4 : -4); }
static u8 f_stair(int x, int y)
{
	return x >= F_IX + 48 ? 200 : x >= F_IX + 8 + (y - F_IY) / 2 * 2 ? 140 : 40;
}

/*
 * Tiled sources: the f_y / f_cb / f_cr picture written in the tiles of
 * the source type (nvt-vpe-pix.c.inc's PIC_MB / PIC_T16X2), read back 1:1
 * as the plain picture; NV12's chroma is the even row's.
 */
static u32 t_off(int type, int plane, int row, int xb)
{
	int nv12 = type != SRC_TYPE_YUV422_MB, lb = nv12 ? F_SW : 2 * F_SW;
	u32 o = plane ? F_SW * F_SH : 0;

	if (type == SRC_TYPE_HEVC)
		return o + (row / 2) * lb * 2 + (xb / 16) * 32 + (row % 2) * 16 + xb % 16;
	if (nv12)
		return o + (row / (plane ? 8 : 16)) * lb * (plane ? 8 : 16) +
		       (xb / 16) * (plane ? 128 : 256) + (row % (plane ? 8 : 16)) * 16 + xb % 16;
	return (row / 16) * lb * 16 + (xb / 32) * 512 + (row % 16) * 32 + xb % 32;
}

static void t_fill(int type)
{
	int x, y;

	for (y = 0; y < F_SH; y++)
		for (x = 0; x < F_SW; x++) {
			if (type == SRC_TYPE_YUV422_MB) {
				writeb(f_y(x, y), px_src + t_off(type, 0, y, x * 2 + 1));
				writeb(x & 1 ? f_cr(x, y) : f_cb(x, y),
				       px_src + t_off(type, 0, y, (x & ~1) * 2 + (x & 1 ? 2 : 0)));
				continue;
			}
			writeb(f_y(x, y), px_src + t_off(type, 0, y, x));
			if (!(y & 1))		/* NV21: Cr, then Cb */
				writeb(x & 1 ? f_cb(x, y) : f_cr(x, y),
				       px_src + t_off(type, 1, y / 2, x));
		}
}

static int t_type;

static void w_tiled(int x, int y, u8 *p)
{
	int sx = F_IX + x, sy = F_IY + y;

	if (t_type != SRC_TYPE_YUV422_MB)
		sy &= ~1;
	p[0] = f_y(sx, F_IY + y);
	p[1] = f_cb(sx & ~1, sy);
	p[2] = f_cr(sx & ~1, sy);
}

static void px_tiles(void)
{
	static const int types[] = { SRC_TYPE_YUV422_MB, SRC_TYPE_YUV420_MB, SRC_TYPE_HEVC };
	unsigned int i;
	int x, y, bad, ok;

	for (i = 0; i < ARRAY_SIZE(types); i++) {
		t_type = types[i];
		t_fill(t_type);
		f_job(ROTATION_ROT_BYPASS, 0);
		fc.glb_img_info.src_type = t_type;
		ok = !f_run();
		px_check(ok && !f_diff(w_tiled), "a tiled source", t_type, ok, 0);
	}
	/* a YUV422 MB copy: the plain copy in tiles of 16x16 pixels (512 bytes) */
	f_fill(f_y);
	f_job(ROTATION_ROT_BYPASS, 0);
	fc.out_img_info[0].out_dup_info[0].des_type = DES_TYPE_YUV422_MB;
	ok = !f_run();
	for (bad = 0, y = 0; y < F_IH; y++)
		for (x = 0; x < F_IW; x++) {
			u32 o = (y / 16) * F_IW * 32 + (x / 16) * 512 + (y % 16) * 32;
			u8 p[3];

			f_src(F_IX + x, F_IY + y, p);
			bad += readb(px_dst + o + (x % 16) * 2 + 1) != p[0] ||
			       readb(px_dst + o + (x % 16 & ~1) * 2 + (x & 1 ? 2 : 0)) !=
			       p[x & 1 ? 2 : 1];
		}
	px_check(ok && !bad, "a YUV422 MB copy", bad, ok, 0);
}

/*
 * The default bitmap mask (mask_bitmap_en, did 0): the map at bm (2 bits
 * an entry, 16 to a word, rows of width / 4 bytes; step 0, an entry 2x2
 * pixels of the source picture): entries (12..15, 6..7) hit with palette
 * entry 3, the rest untouched.
 */
static bool b_in(int x, int y) { return x >= 24 && x < 32 && y >= 12 && y < 16; }

static void w_bmp(int x, int y, u8 *p)
{
	f_src(F_IX + x, F_IY + y, p);
	if (b_in(F_IX + x, F_IY + y)) {
		p[0] = 0x23;
		p[1] = 0x43;
		p[2] = 0x63;
	}
}

static void px_bitmap(u8 __iomem *bm)
{
	int x, y, ok;

	memset_io(bm, 0, 16 * 32);
	for (y = 6; y < 8; y++)
		for (x = 12; x < 16; x++)
			writeb(readb(bm + y * 16 + x / 4) | 3 << (x % 4 * 2), bm + y * 16 + x / 4);
	f_fill(f_y);
	f_job(ROTATION_ROT_BYPASS, 0);
	fc.mask_param.mask_bitmap_en = 1;
	fc.mask_param.mask_bitmap_did = 0;
	fc.mask_param.bitmap_step = 0;
	fc.mask_param.bitmap_width = 64;
	fc.mask_param.bitmap_height = 32;
	fc.mask_param.mask_map_addr = PX_REF + 0x383000;
	ok = !f_run();
	px_check(ok && !f_diff(w_bmp), "the default bitmap mask", ok, 0, 0);
}

/*
 * Motion detection: the 64x32 part in 16x16 windows (4 x 2, one column),
 * the event map at md (row r in slot r + 1: slot 1 is row 0), the
 * statistics at md + 0x1000, the level map (all level 0) at md + 0x2000
 */
static u8 md_y;		/* window (2, 0)'s luma; 0: every pixel 20 */
static u8 f_md(int x, int y)
{
	if (!md_y)
		return 20;
	return x >= F_IX + 32 && x < F_IX + 48 && y < F_IY + 16 && y >= F_IY ? md_y :
	       100 + ((x ^ y) & 7);
}

static int md_run(bool clr)
{
	struct md_param_s *m = &fc.md_param;
	int l;

	f_fill(f_md);
	f_job(ROTATION_ROT_BYPASS, FUNC_MD_EN);
	m->md_win_size = 0;		/* 16 */
	m->md_win_width_num = F_IW / 16;
	m->md_win_y_num = F_IH / 16;
	m->md_clr = clr;
	m->md_evt_duplicate = 1;
	m->md_scene_change_th = 64;
	for (l = 0; l < 4; l++) {
		m->md_lv[l].alpha = 32;
		m->md_lv[l].one_min_alpha = 0x7fe0;
		m->md_lv[l].lum_diff_th = 150;
		m->md_lv[l].tex_diff_th = 100;
		m->md_lv[l].gm_md2_th = 50;
		m->md_lv[l].tex_th = 50;
	}
	m->md_dma.md_evt_dp0_addr = PX_REF + 0x380000;
	m->md_dma.md_star_addr = m->md_dma.md_staw_addr = PX_REF + 0x381000;
	m->md_dma.md_lv_addr = PX_REF + 0x382000;
	return !f_run();
}

static void px_md(u8 __iomem *md)
{
	int ok;

	memset_io(md, 0, 0x3000);
	md_y = 103;
	ok = md_run(false);
	px_check(ok && readb(md + 32) == 0xff && fc.col_info.col_size_info[0].md_win_x_num == 4,
		 "MD: the first job learns: no event (both bits 1)", readb(md + 32), ok, 0);
	md_y = 220;
	ok = md_run(false);
	px_check(ok && readb(md + 32) == 0xcf && !fc.md_param.md_scene_status,
		 "MD: window (2, 0) changed: its two event bits 0, no scene change",
		 readb(md + 32), fc.md_param.md_scene_status, 0);
	/* a job's md_clr is not written to 0x008 [23] (the vendor's vpe321_drv neither) */
	ok = md_run(true);
	px_check(ok && readb(md + 32) == 0xcf, "MD: md_clr in the job, not in the registers",
		 readb(md + 32), ok, 0);
	md_y = 0;
	ok = md_run(false);
	px_check(ok && readb(md + 32) == 0 && fc.md_param.md_scene_status == 1,
		 "MD: every window darker: all events, scene change (0x400 [9])",
		 readb(md + 32), fc.md_param.md_scene_status, 0);
}

static void px_feat(void)
{
	u8 __iomem *ref = ioremap(PX_REF, 0x400000);
	int x, y, i, last, ok, d;

	if (!ref) {
		px_check(false, "ioremap ref", 0, 0, 0);
		return;
	}
	f_fill(f_y);

	/* rotation and flips (vpe321_drv: the processed part in the turned picture) */
	f_job(ROTATION_ROT_CLOCKWISE, 0);
	px_check(!f_run() && !f_diff(w_cw), "rotation clockwise", 0, 0, 0);
	f_job(ROTATION_ROT_COUNTERCLOCKWISE, 0);
	px_check(!f_run() && !f_diff(w_ccw), "rotation counter-clockwise", 0, 0, 0);
	f_job(ROTATION_ROT_HFLIP, 0);
	px_check(!f_run() && !f_diff(w_h), "H flip", 0, 0, 0);
	f_job(ROTATION_ROT_VFLIP, 0);
	px_check(!f_run() && !f_diff(w_v), "V flip", 0, 0, 0);

	/* masks */
	f_mask(0, 256, 0);
	px_check(!f_run() && !f_diff(w_mask), "mask inside", 0, 0, 0);
	f_mask(1, 256, 0);
	px_check(!f_run() && !f_diff(w_mask), "mask outside", 0, 0, 0);
	f_mask(2, 256, 0);
	px_check(!f_run() && !f_diff(w_mask), "mask outline", 0, 0, 0);
	f_mask(0, 64, 0);
	px_check(!f_run() && !f_diff(w_mask), "mask alpha 64", 0, 0, 0);
	f_mask(0, 256, 1);
	px_check(!f_run() && !f_diff(w_mask), "mask mosaic", 0, 0, 0);

	/*
	 * TMNR: a flat 110 against an NV12 reference of 100 above and 200
	 * below (the part's size): the top moves toward it, further with
	 * a stronger 3D strength; the bottom (moved by 90) stays; out of
	 * the pipe nothing happens; the result is the reference written.
	 */
	f_fill(f_flat110);
	for (y = 0; y < F_IH; y++)
		memset_io(ref + y * F_IW, y < F_IH / 2 ? 100 : 200, F_IW);
	memset_io(ref + F_IW * F_IH, 0x80, F_IW * F_IH / 2);
	last = 110;
	for (i = 8; i <= 32; i *= 2) {
		f_tmnr(i, false);
		ok = !f_run();
		d = f_oy(0, 0);
		px_check(ok && d < last && d > 100 && f_oy(0, F_IH - 1) == 110,
			 "TMNR toward the reference", d, last, i);
		last = d;
	}
	{
		u8 __iomem *rw = ref + (PX_REFW - PX_REF);

		ok = 1;
		for (y = 0; y < F_IH; y++)
			for (x = 0; x < F_IW; x++)
				ok &= readb(rw + y * F_IW + x) == f_oy(x, y);
		px_check(ok, "TMNR result written as the next reference", 0, 0, 0);
	}
	f_tmnr(32, true);
	px_check(!f_run() && f_oy(0, 0) == 110, "TMNR out of the pipe (PIPE_NULL)",
		 f_oy(0, 0), 0, 0);

	/* sharpening: the step across an edge grows with the strength */
	f_fill(f_edge);
	last = 100;
	for (i = 4; i <= 32; i *= 2) {
		struct sharpen_param_s *s = &fc.sharpen_param;

		f_job(ROTATION_ROT_BYPASS, FUNC_SHP_EN);
		s->edge_weight_th = 2;
		s->edge_weight_gain = 175;
		s->edge_sharp_str1 = s->edge_sharp_str2 = s->flat_sharp_str = i;
		s->bright_halo_clip = s->dark_halo_clip = 255;
		ok = !f_run();
		d = f_oy(32, 4) - f_oy(31, 4);
		px_check(ok && d > last && f_oy(4, 4) == 60 && f_oy(60, 4) == 160,
			 "sharpening", d, last, i);
		last = d;
	}
	fc.pipe_mode.mode = PIPE_NULL;
	ok = !f_run();
	px_check(ok && f_oy(32, 4) - f_oy(31, 4) == 100, "sharpening out of the pipe",
		 f_oy(32, 4) - f_oy(31, 4), 0, 0);

	/*
	 * edge smoothing: a staircase changes, the straight edge does not.
	 * vpe321_drv (as the vendor's) writes the edge smoothing registers
	 * only with sharpening on (kflow_vpe always turns both on): sharpen
	 * at strength 0.
	 */
	f_fill(f_stair);
	f_job(ROTATION_ROT_BYPASS, FUNC_EDGE_SMOOTH_EN | FUNC_SHP_EN);
	fc.edge_smooth_param.edeng_th_lo = 10;
	fc.edge_smooth_param.edeng_th_hi = 70;
	fc.edge_smooth_param.ew_lo = 2;
	fc.edge_smooth_param.ew_hi = 32;
	fc.edge_smooth_param.ew_slope = 3;
	fc.edge_smooth_param.ds_fa = 1;
	fc.edge_smooth_param.ds_fb = 4;
	fc.edge_smooth_param.ds_fc = 6;
	ok = !f_run();
	{
		int stair = 0, straight = 0;

		for (y = 0; y < F_IH; y++)
			for (x = 0; x < F_IW; x++) {
				int ch = f_oy(x, y) != f_stair(F_IX + x, F_IY + y);

				stair += ch && x < 46;
				straight += ch && x >= 49;
			}
		px_check(ok && stair && !straight, "edge smoothing", stair, straight, 0);
	}

	/* MRNR (and the TV range it works in): +-4 noise flattened */
	f_fill(f_noise);
	f_job(ROTATION_ROT_BYPASS, FUNC_MRNR_EN);
	fc.mrnr_param.nr_strength_y[0] = 15;
	memset(fc.mrnr_param.t_y_edge_smoothing_l1, 64, 8);
	ok = !f_run();
	for (x = 2; x < F_IW - 2; x++)
		ok &= f_oy(x, 4) >= 97 && f_oy(x, 4) <= 103;
	px_check(ok, "MRNR", f_oy(2, 4), f_oy(3, 4), 0);

	px_tiles();
	px_bitmap(ref + 0x383000);
	px_md(ref + 0x380000);

	/* range conversion of the output (PC to TV) */
	f_fill(f_flat110);
	f_job(ROTATION_ROT_BYPASS, 0);
	fc.out_img_info[0].res_des_drt = 2;
	ok = !f_run();
	px_check(ok && f_oy(0, 0) == 16 + (110 * 219 + 127) / 255, "range conversion",
		 f_oy(0, 0), 0, 0);
	iounmap(ref);
}

static void px_all(void)
{
	unsigned int i;

	px_src = ioremap(PX_SRC, PX_SIZE);
	px_dst = ioremap(PX_DST, PX_SIZE);
	if (!px_src || !px_dst) {
		px_check(false, "ioremap", 0, 0, 0);
		goto out;
	}
	if (pixels & 1)
		for (i = 0; i < ARRAY_SIZE(px_jobs); i++)
			px_run(&px_jobs[i]);
	if (pixels & 2)
		px_feat();
out:
	pr_info("vpe321_selftest: %d checks, %d failed\n", px_checks, px_failed);
	if (px_src)
		iounmap(px_src);
	if (px_dst)
		iounmap(px_dst);
}

static int __init vpe321_selftest_init(void)
{
	void __iomem *mk = marker ? ioremap(0xFE2B0000, 0x1000) : NULL;
	void __iomem *regs = dumpregs ? ioremap(0xFE2A0000, 0x1000) : NULL;
	struct vpe321_job_list_s *jl = kzalloc(sizeof(*jl), GFP_KERNEL);
	struct vpe321_config_s *c = kcalloc(jobs, sizeof(*c), GFP_KERNEL);
	int i, j;

	pr_info("vpe321_selftest: sizeof config %zu list %zu col_get %zu status@%zu list@%zu\n",
		sizeof(*c), sizeof(*jl), sizeof(struct col_info_get_s),
		offsetof(struct vpe321_config_s, job_status),
		offsetof(struct vpe321_config_s, config_list));
	if (!jl || !c)
		goto out;
	if (pixels) {
		px_all();
		goto out;
	}
	rs = seed ? seed : 1;
	for (i = 0; i < n; i++) {
		VOS_INIT_LIST_HEAD(&jl->job_list);
		jl->callback = cb;
		jl->job_num = jobs;
		for (j = 0; j < jobs; j++) {
			gen(&c[j]);
			pr_info("");
			columns(&c[j], kdrv_vpe321_get);
			vos_list_add_tail(&c[j].config_list, &jl->job_list);
		}
		if (mk)
			writel(i, mk);
		reinit_completion(&done);
		kdrv_vpe321_trigger(0, jl);
		if (!wait_for_completion_timeout(&done, HZ)) {
			pr_info("C %d timeout\n", i);
			msleep(100);
			continue;
		}
		pr_info("C %d st=", i);
		for (j = 0; j < jobs; j++)
			pr_cont("%d,", c[j].job_status);
		pr_cont(" md=%u/%u", c[0].md_param.md_scene_status,
			c[0].md_param.md_tamper_status);
		if (regs)
			pr_cont(" r0=%08x r400=%08x r404=%08x", readl(regs), readl(regs + 0x400), readl(regs + 0x404));
		pr_cont("\n");
	}
out:
	kfree(c);
	kfree(jl);
	if (mk)
		iounmap(mk);
	if (regs)
		iounmap(regs);
	return 0;
}
module_init(vpe321_selftest_init);
static void __exit vpe321_selftest_exit(void)
{
}
module_exit(vpe321_selftest_exit);
