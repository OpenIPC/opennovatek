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

#define PX_SRC		0x07000000u	/* media area, not Linux's */
#define PX_DST		0x08000000u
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

static void fill_src(int w, int h, bool nv12)
{
	int x, y;

	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			if (nv12) {
				writeb(pat_y(x, y), px_src + y * w + x);
				if (!(y & 1))
					writeb(x & 1 ? PAT_CR : pat_cb(x & ~1, y),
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
	return nv12 ? readb(px_dst + fw * fh + (y / 2) * fw + x) :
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

static void px_all(void)
{
	unsigned int i;

	px_src = ioremap(PX_SRC, PX_SIZE);
	px_dst = ioremap(PX_DST, PX_SIZE);
	if (!px_src || !px_dst) {
		px_check(false, "ioremap", 0, 0, 0);
		goto out;
	}
	for (i = 0; i < ARRAY_SIZE(px_jobs); i++)
		px_run(&px_jobs[i]);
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
