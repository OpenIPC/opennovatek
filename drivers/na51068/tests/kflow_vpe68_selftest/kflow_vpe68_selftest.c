// SPDX-License-Identifier: GPL-2.0
/*
 * kflow_vpe68_selftest.ko: em jobs through the "kflow_vpe" entity's
 * putjob (open_kflow_vpe on NA51068, or the vendor's kflow_vpe.ko with
 * vendor=1: its em and kflow use the SDK's job layout), a deterministic
 * series of them (scaling, crops, windows, holes, flips, rotation, fills,
 * 4:2:0 and 4:2:2, background palette entries), one chain at a time.
 * Under qemu-bench with -global nvt-engine.trace=on -d unimp -D TRACE the
 * engine logs every list command, and each chain's index is written to
 * 0xFE2B0000 first: the open and the vendor flow are compared list for
 * list (tests/vpe321_mkref.py turns a run into a reference).
 *   insmod kflow_vpe68_selftest.ko n=100 seed=1 [vendor=1] [chain=2] [feat=1]
 * pixels=1 checks the outputs of em jobs with the fd's masks, a pattern
 * image and TMNR instead (qemu-bench's VPE321 model): see px_all().
 * feat=1 sets each job's fd up first through /dev/kflow_vpe (masks,
 * TMNR, a pattern image; a hole with a second destination): see
 * gen_feat().
 * mdtrace=1 (with vendor=1 under the vendor's flow) turns an fd's motion
 * detection on (16x16 windows, buffers, a level vplane window) and runs
 * eight em jobs (a PARAM_RST before the seventh), each after a marker:
 * the open and the vendor flow's MD registers are compared in the traces.
 * Prints "C <i> st=<status of each job>" per chain and a summary; the
 * module stays loaded (rmmod it).
 */
#include <linux/completion.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <kflow_common/em.h>
#include <kflow_videoprocess/vpe_ioctl.h>

static int n = 50, seed = 1, vendor, chain = 1, marker = 1;
module_param(n, int, 0444);
module_param(seed, int, 0444);
module_param(vendor, int, 0444);
MODULE_PARM_DESC(vendor, "the vendor's em / kflow_vpe: jobs in the SDK layout");
module_param(chain, int, 0444);
MODULE_PARM_DESC(chain, "jobs per chain (1..4)");
module_param(marker, int, 0444);
static int feat;
module_param(feat, int, 0444);
MODULE_PARM_DESC(feat, "1: per-fd masks, TMNR, pattern images and PIP before each job");
MODULE_LICENSE("GPL");

/* a /dev/kflow_vpe command on kernel memory (the vendor's module exports none) */
static struct file *kf;
static long st_ioc(unsigned int cmd, void *arg)
{
	mm_segment_t old = get_fs();
	long r;

	set_fs(KERNEL_DS);
	r = kf->f_op->unlocked_ioctl(kf, cmd, (unsigned long)arg);
	set_fs(old);
	return r;
}

#define SRC_PA	0x07000000
#define DST_PA	0x07800000

static DECLARE_COMPLETION(root_done);
static int st_root_cb(void *job)
{
	complete(&root_done);
	return 0;
}

#include "../kflow_vpe68_gen.h"

/*
 * The vendor's em and kflow use the SDK's job layout: struct
 * video_bufinfo_t without the word at 0x08 em.h has (as di_selftest).
 */
#define SDK_JOB_SIZE	(sizeof(struct video_entity_job_t) - 8)

static void to_sdk(u8 *d, const struct video_entity_job_t *j)
{
	const u8 *p = (const u8 *)j;
	size_t in = offsetof(struct video_entity_job_t, in_buf);
	size_t out = offsetof(struct video_entity_job_t, out_buf);

	memcpy(d, p, in + 8);
	memcpy(d + in + 8, p + in + 12, out - in - 12 + 8);
	memcpy(d + out - 4 + 8, p + out + 12, sizeof(*j) - out - 12);
}

/*
 * pixels=1: em jobs through kflow_vpe with the fd's masks, pattern image
 * and TMNR, the outputs checked against qemu-bench's VPE321 model (its
 * docs/novatek.md, "VPE pixel work"): a 128x64 picture 1:1 into a frame of
 * its size, sharpening and edge smoothing off.
 *   kflow_vpe68_selftest: pixels: N checks, M failed
 */
static int pixels;
module_param(pixels, int, 0444);
MODULE_PARM_DESC(pixels, "1: pixel checks of masks, pattern images and TMNR (qemu-bench)");

#define PX_W		128
#define PX_H		64
#define PX_SRC2		0x07100000
#define PX_PAT		0x07200000
#define PX_MTN		0x07300000
#define PX_MD_EVT	0x07400000	/* MD: the event map, 4 rows x 256 */
#define PX_MD_STA	0x07410000	/* the statistics, 4 x 8 x 32 */
#define PX_BMP		0x07420000	/* the bitmap mask */

static int px_checks, px_failed;
static u8 __iomem *px_s, *px_s2, *px_d, *px_p;

static void px_check(bool ok, const char *what, int a, int b)
{
	px_checks++;
	if (!ok && px_failed++ < 20)
		pr_err("kflow_vpe68_selftest: FAIL %s (%d %d)\n", what, a, b);
}

static u8 px_y(int x, int y) { return (x * 3 + y * 5 + ((x * y) & 7)) & 0xff; }
static u8 px_cb(int x, int y) { return ((x & ~1) * 2 + y * 3) & 0xff; }
static u8 px_cr(int x, int y) { return ((x & ~1) + y * 7 + 64) & 0xff; }

/* a w x h packed 4:2:2 picture (Cb Y0 Cr Y1) at p from per-pixel functions */
static void px_fill422(u8 __iomem *p, int w, int h, u8 (*fy)(int, int),
		       u8 (*fb)(int, int), u8 (*fr)(int, int))
{
	int x, y;

	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			writeb(fy(x, y), p + (y * w + x) * 2 + 1);
			writeb(x & 1 ? fr(x, y) : fb(x, y), p + (y * w + (x & ~1)) * 2 + (x & 1 ? 2 : 0));
		}
}

/* (Y, Cb, Cr) of pixel (x, y) of a packed 4:2:2 picture */
static void px_get(const u8 __iomem *p, int w, int x, int y, u8 *v)
{
	v[0] = readb(p + (y * w + x) * 2 + 1);
	v[1] = readb(p + (y * w + (x & ~1)) * 2);
	v[2] = readb(p + (y * w + (x & ~1)) * 2 + 2);
}

/*
 * one em job: the whole w x h source (fmt 0x20 4:2:2, 0x10 NV12) 1:1 into
 * the frame, with nx more properties
 */
static int mdtrace;
module_param(mdtrace, int, 0444);
MODULE_PARM_DESC(mdtrace, "1: MD jobs for the traces (vendor=1: the vendor's flow)");

static int px_job_p(struct video_entity_t *e, void *container, u32 src, u32 fmt,
		    const struct video_property_t *x, int nx)
{
	static struct st_job s;
	static u8 sdk[SDK_JOB_SIZE];
	int k = 0, ok;

	memset(&s, 0, sizeof(s));
	s.job.fd = EM_FD(TYPE_VPE, 0, 0, 0);
	s.job.entity = e;
	s.job.container = container;
	s.job.callback = st_root_cb;
	s.job.in_prop.max_p_num = ARRAY_SIZE(s.in);
	s.job.in_prop.p = s.in;
	s.job.out_prop.max_p_num = ARRAY_SIZE(s.out);
	s.job.out_prop.p = s.out;
#define P(i, v) do { s.in[k].id = (i); s.in[k].value = (v); k++; } while (0)
	P(ID_SRC_FMT, fmt);
	P(ID_SRC_BG_DIM, PX_W << 16 | PX_H);
	P(ID_SRC_XY, 0);
	P(ID_SRC_DIM, PX_W << 16 | PX_H);
	P(ID_DST_FMT, fmt);
	P(ID_DST_BG_DIM, PX_W << 16 | PX_H);
	P(ID_DST_XY, 0);
	P(ID_DST_DIM, PX_W << 16 | PX_H);
	P(ID_VPE_FEATURE, 0);
	while (nx-- > 0)
		s.in[k++] = *x++;
#undef P
	s.job.in_buf.count = 1;
	s.job.in_buf.buf[0].btype = fmt;
	s.job.in_buf.buf[0].addr_pa = src;
	s.job.in_buf.buf[0].size = PX_W * PX_H * 2;
	s.job.out_buf.count = 1;
	s.job.out_buf.buf[0].btype = fmt;
	s.job.out_buf.buf[0].addr_pa = DST_PA;
	s.job.out_buf.buf[0].size = PX_W * PX_H * 2;
	memset_io(px_d, 0xee, PX_W * PX_H * 2);
	reinit_completion(&root_done);
	if (vendor) {		/* the vendor's em: the SDK's layout; status not compared */
		to_sdk(sdk, &s.job);
		if (e->ops->putjob(sdk))
			return -1;
		return wait_for_completion_timeout(&root_done, 2 * HZ) ? 0 : -1;
	}
	if (e->ops->putjob(&s.job))
		return -1;
	ok = wait_for_completion_timeout(&root_done, 2 * HZ) && s.job.status == JOB_STATUS_FINISH;
	return ok ? 0 : -1;
}

static int px_job(struct video_entity_t *e, void *container, u32 src, u32 fmt)
{
	return px_job_p(e, container, src, fmt, NULL, 0);
}

/* output pixels (4:2:2) that differ from want(x, y): Y, and Cb at even x, Cr at odd */
static int px_diff(void (*want)(int x, int y, u8 *v))
{
	int x, y, bad = 0;
	u8 w[3], g[3];

	for (y = 0; y < PX_H; y++)
		for (x = 0; x < PX_W; x++) {
			want(x, y, w);
			px_get(px_d, PX_W, x, y, g);
			bad += g[0] != w[0] || g[x & 1 ? 2 : 1] != w[x & 1 ? 2 : 1];
		}
	return bad;
}

/* the mask: [16, 48) x [8, 24) of the source, palette entry 1 */
static int m_area, m_alpha, m_mosaic;
static const u8 m_pal[3] = { 0xa0, 0xf0, 0x30 };

static bool m_in(int x, int y) { return x >= 16 && x < 48 && y >= 8 && y < 24; }

static void w_mask(int x, int y, u8 *v)
{
	bool in = m_in(x, y), hit = m_area == 1 ? !in : m_area == 0 && in;
	u8 m[3];
	int k;

	px_get(px_s, PX_W, x, y, v);
	if (!hit)
		return;
	memcpy(m, m_pal, 3);
	if (m_mosaic) {		/* the 8x8 block's mean (the fd's default block) */
		unsigned int sum[3] = { 0, 0, 0 };
		int i, j;
		u8 q[3];

		for (j = 0; j < 8; j++)
			for (i = 0; i < 8; i++) {
				px_get(px_s, PX_W, x / 8 * 8 + i, y / 8 * 8 + j, q);
				for (k = 0; k < 3; k++)
					sum[k] += q[k];
			}
		for (k = 0; k < 3; k++)
			m[k] = (sum[k] + 32) / 64;
	}
	for (k = 0; k < 3; k++)
		v[k] = (m[k] * m_alpha + v[k] * (256 - m_alpha) + 128) >> 8;
}

static void px_mask(int fd, int area, int alpha, int mosaic)
{
	mask_win_t w = { .fd = fd, .mask_idx = 0, .enable = 1, .mask_area = area,
			 .point = { { 16, 8 }, { 48, 8 }, { 48, 24 }, { 16, 24 } } };
	mask_param_t p = { .fd = fd, .mask_idx = 0, .mosaic_en = mosaic, .alpha = alpha,
			   .pal_sel = 1 };

	st_ioc(VPE_IOC_SET_MASK_WIN_INFO, &w);
	st_ioc(VPE_IOC_SET_MASK_PARAM_INFO, &p);
	m_area = area;
	m_alpha = alpha;
	m_mosaic = mosaic;
}

/* the pattern: 64x32 at (64, 0) (x 50 %, w 50 %, h 50 %), the rest palette 2 */
static u8 pt_y(int x, int y) { return (200 - x - y) & 0xff; }
static u8 pt_cb(int x, int y) { return (x * 4) & 0xff; }
static u8 pt_cr(int x, int y) { return (y * 4) & 0xff; }

static void w_pat(int x, int y, u8 *v)
{
	if (x >= 64 && y < 32) {
		px_get(px_p, 64, x - 64, y, v);
	} else {
		v[0] = 0x42;
		v[1] = 0x43;
		v[2] = 0x44;
	}
}

/* the bitmap: entries (8..11, 4..5) hit (1), each 2x2 pixels: palette 1 */
static bool b_in(int x, int y) { return x >= 16 && x < 24 && y >= 8 && y < 12; }

static void w_bmp(int x, int y, u8 *v)
{
	px_get(px_s, PX_W, x, y, v);
	if (b_in(x, y))
		memcpy(v, m_pal, 3);
}

/*
 * MD: NV12 128x64 in 16x16 windows, 8 x 4, the luma 100 + a little
 * texture, window (2, 1) at val; one MD job; the event map's first byte
 * (windows 0..3) of row slots 1..3 (row r in slot r + 1)
 */
static int md_job(struct video_entity_t *e, void *container, int val, u8 *ev)
{
	u8 __iomem *m = ioremap(PX_MD_EVT, 0x400);
	int x, y, r, ok;

	for (y = 0; y < PX_H; y++)
		for (x = 0; x < PX_W; x++)
			writeb(x >= 32 && x < 48 && y >= 16 && y < 32 ? val : 100 + ((x ^ y) & 7),
			       px_s + y * PX_W + x);
	memset_io(px_s + PX_W * PX_H, 0x80, PX_W * PX_H / 2);
	ok = !px_job(e, container, SRC_PA, 0x10);
	for (r = 0; r < 3; r++)
		ev[r] = m ? readb(m + 32 * (r + 1)) : 0;
	if (m)
		iounmap(m);
	return ok;
}

static u32 md_sts(int fd, int id)
{
	md_sts_info_t s = { .fd = fd, .id = id };

	st_ioc(VPE_IOC_GET_MD_STS_INFO, &s);
	return s.value;
}

static void px_md(struct video_entity_t *e, void *container, int fd)
{
	md_win_size_t ws = { .fd = fd, .width = 16, .height = 16 };
	md_buf_info_t b = { .fd = fd, .evt_buf = { .p_addr = PX_MD_EVT, .size = 0x400 },
			    .sta_buf = { .p_addr = PX_MD_STA, .size = 0x400 } };
	md_param_info_t rst = { .fd = fd, .id = VPE_IOC_MD_PARAM_RST, .value = 1 };
	md_evt_info_t ei = { .fd = fd };
	fd_en_info_t on = { .fd = fd, .enable = 1 }, off = { .fd = fd, .enable = 0 };
	u8 ev[3];
	int ok;

	st_ioc(VPE_IOC_SET_MD_WIN_SIZE, &ws);
	st_ioc(VPE_IOC_SET_MD_BUF_INFO, &b);
	st_ioc(VPE_IOC_SET_MD_ENABLE, &on);
	ok = md_job(e, container, 103, ev);
	px_check(ok && ev[0] == 0xff && ev[1] == 0xff && ev[2] == 0xff,
		 "MD: the first job learns, no event", ev[1], ev[2]);
	st_ioc(VPE_IOC_GET_MD_EVT_INFO, &ei);
	px_check(ei.region.img_width == PX_W && ei.region.img_height == PX_H &&
		 ei.region.win_size.width == 16 && ei.region.win_width_num == 8 &&
		 ei.region.win_y_num == 4 && ei.region.col_num == 0 &&
		 ei.region.win_x_num[0] == 8 && ei.evt_buf.p_addr == PX_MD_EVT,
		 "MD_EVT_INFO: the job's windows, the event buffer", ei.region.win_width_num,
		 ei.region.win_y_num);
	ok = md_job(e, container, 220, ev);
	px_check(ok && ev[0] == 0xff && ev[1] == 0xcf && ev[2] == 0xff,
		 "MD: window (2, 1) changed: both its event bits 0, in row slot 2", ev[0], ev[1]);
	px_check(!md_sts(fd, VPE_IOC_MD_STS_SCENE_CHG) && !md_sts(fd, VPE_IOC_MD_STS_TAMPER),
		 "MD: one window: no scene change, no tamper", 0, 0);
	/*
	 * PARAM_RST: kflow puts md_clr in the next job, but vpe321_drv (the
	 * vendor's too: traced) does not write it to 0x008 [23], so the
	 * engine keeps its background: the event stays
	 */
	st_ioc(VPE_IOC_SET_MD_PARAM, &rst);
	ok = md_job(e, container, 220, ev);
	px_check(ok && ev[1] == 0xcf, "MD: PARAM_RST does not reach the engine", ev[1], 0);
	{
		int x, y;

		for (y = 0; y < PX_H; y++)
			for (x = 0; x < PX_W; x++)
				writeb(20, px_s + y * PX_W + x);
		ok = !px_job(e, container, SRC_PA, 0x10);
		px_check(ok && md_sts(fd, VPE_IOC_MD_STS_SCENE_CHG) == 1,
			 "MD: every window darker: scene change", 0, 0);
	}
	st_ioc(VPE_IOC_SET_MD_ENABLE, &off);
}

/* mdtrace=1: MD jobs for the traces, each after a marker (0x100 + i) */
static void px_mdtrace(struct video_entity_t *e, void *container, void __iomem *mk)
{
	int fd = EM_FD(TYPE_VPE, 0, 0, 0), i;
	md_win_size_t ws = { .fd = fd, .width = 16, .height = 16 };
	md_buf_info_t b = { .fd = fd, .evt_buf = { .p_addr = PX_MD_EVT, .size = 0x400 },
			    .sta_buf = { .p_addr = PX_MD_STA, .size = 0x400 } };
	md_lv_vplane_info_t lv = { .fd = fd, .width = 128, .height = 64,
				   .win = { { .valid = 1, .x = 32, .y = 16, .w = 32, .h = 16,
					      .lv = 2 } } };
	md_param_info_t rst = { .fd = fd, .id = VPE_IOC_MD_PARAM_RST, .value = 1 };
	fd_en_info_t on = { .fd = fd, .enable = 1 };
	u8 ev[3];

	px_s = ioremap(SRC_PA, 0x10000);
	px_d = ioremap(DST_PA, 0x10000);
	if (!px_s || !px_d)
		goto out;
	st_ioc(VPE_IOC_SET_MD_WIN_SIZE, &ws);
	st_ioc(VPE_IOC_SET_MD_BUF_INFO, &b);
	st_ioc(VPE_IOC_SET_MD_LV_VPLANE_INFO, &lv);
	st_ioc(VPE_IOC_SET_MD_ENABLE, &on);
	for (i = 0; i < 8; i++) {
		if (i == 6)
			st_ioc(VPE_IOC_SET_MD_PARAM, &rst);
		if (mk)
			writel(0x100 + i, mk);
		md_job(e, container, i & 1 ? 220 : 103, ev);
		pr_info("kflow_vpe68_selftest: md job %d: events %02x %02x %02x\n", i, ev[0],
			ev[1], ev[2]);
	}
out:
	if (px_s)
		iounmap(px_s);
	if (px_d)
		iounmap(px_d);
}

/* the source, its top left quarter again in the top right one */
static void w_pip(int x, int y, u8 *v)
{
	px_get(px_s, PX_W, x >= 64 && y < 32 ? x - 64 : x, y, v);
}

static void px_all(struct video_entity_t *e, void *container)
{
	int fd = EM_FD(TYPE_VPE, 0, 0, 0), x, y, ok;
	fd_en_info_t off = { .fd = fd, .enable = 0 };
	fd_edgesmooth_param_t es = { .fd = fd };
	palette_config_t pal1 = { 1, 0xa0, 0xf0, 0x30 }, pal2 = { 2, 0x42, 0x43, 0x44 };

	px_s = ioremap(SRC_PA, 0x10000);
	px_s2 = ioremap(PX_SRC2, 0x10000);
	px_p = ioremap(PX_PAT, 0x10000);
	px_d = ioremap(DST_PA, 0x10000);
	if (!px_s || !px_s2 || !px_p || !px_d) {
		px_check(false, "ioremap", 0, 0);
		goto out;
	}
	/* sharpening and edge smoothing off: the pixels are the model's exact ones */
	st_ioc(VPE_IOC_SET_SHARPEN_ENABLE, &off);
	st_ioc(VPE_IOC_GET_EDGE_SMOOTH_INFO, &es);
	es.fd = fd;
	es.param.edge_smooth_en = 0;
	st_ioc(VPE_IOC_SET_EDGE_SMOOTH_INFO, &es);
	st_ioc(VPE_IOC_SET_PALETTE_INFO, &pal1);
	st_ioc(VPE_IOC_SET_PALETTE_INFO, &pal2);
	px_fill422(px_s, PX_W, PX_H, px_y, px_cb, px_cr);

	/* masks through VPE_IOC_SET_MASK_WIN_INFO / _PARAM_INFO */
	px_mask(fd, VPE_MASK_INSIDE, 256, 0);
	ok = !px_job(e, container, SRC_PA, 0x20);
	px_check(ok && !px_diff(w_mask), "mask inside, opaque", ok, 0);
	px_mask(fd, VPE_MASK_INSIDE, 64, 0);
	ok = !px_job(e, container, SRC_PA, 0x20);
	px_check(ok && !px_diff(w_mask), "mask alpha 64", ok, 0);
	px_mask(fd, VPE_MASK_OUTSIDE, 256, 0);
	ok = !px_job(e, container, SRC_PA, 0x20);
	px_check(ok && !px_diff(w_mask), "mask outside", ok, 0);
	px_mask(fd, VPE_MASK_INSIDE, 256, 1);
	ok = !px_job(e, container, SRC_PA, 0x20);
	px_check(ok && !px_diff(w_mask), "mask mosaic", ok, 0);
	{
		mask_win_t w = { .fd = fd, .mask_idx = 0, .enable = 0 };

		st_ioc(VPE_IOC_SET_MASK_WIN_INFO, &w);
		ok = !px_job(e, container, SRC_PA, 0x20);
		m_area = 3;	/* nothing hit */
		px_check(ok && !px_diff(w_mask), "mask off", ok, 0);
	}

	/* a pattern image instead of the source */
	{
		pat_img_info_t pi = { .index = 2, .type = 0x20, .buf_addr = PX_PAT,
				      .buf_size = 64 * 32 * 2, .width = 64, .height = 32 };
		pat_img_sel_info_t ps = { .fd = fd, .index = 2, .x = 50, .y = 0, .w = 50, .h = 50,
					  .bg_color_sel = 2 };

		px_fill422(px_p, 64, 32, pt_y, pt_cb, pt_cr);
		st_ioc(VPE_IOC_SET_PATTERN_IMAGE, &pi);
		st_ioc(VPE_IOC_SET_PATTERN_SEL, &ps);
		ok = !px_job(e, container, SRC_PA, 0x20);
		px_check(ok && !px_diff(w_pat), "pattern image", ok, 0);
		ps.index = VPE_PATTERN_SEL_DISABLE;
		st_ioc(VPE_IOC_SET_PATTERN_SEL, &ps);
	}

	/*
	 * picture in picture: the hole (64, 0) 64x32 and the second
	 * destination there, the second part the source's top left 64x32:
	 * kflow_vpe's two outputs into the one frame
	 */
	{
		static const struct video_property_t pip[] = {
			{ .id = 0x301, .value = 64 << 16 | 0 }, { .id = 0x302, .value = 64 << 16 | 32 },
			{ .id = 0x104, .value = 64 << 16 | 0 }, { .id = 0x105, .value = 64 << 16 | 32 },
			{ .id = 0x005, .value = 0 }, { .id = 0x006, .value = 64 << 16 | 32 },
		};

		ok = !px_job_p(e, container, SRC_PA, 0x20, pip, ARRAY_SIZE(pip));
		px_check(ok && !px_diff(w_pip), "picture in picture", ok, 0);
	}

	/*
	 * TMNR: the fd's previous source is the reference (NV12): a flat
	 * 100, then a flat 110 moves toward it by its 3D strength (16: half
	 * the way), within the motion thresholds k1 20 / k2 30
	 */
	{
		fd_tmnr_buf_info_t b = { .fd = fd, .pbuf_addr = { PX_MTN, PX_MTN + 0x8000 },
					 .pbuf_size = 0x8000 };
		fd_tmnr_param_t t = { .fd = fd };
		fd_en_info_t on = { .fd = fd, .enable = 1 };
		int y0, y1;

		st_ioc(VPE_IOC_GET_TMNR_INFO, &t);
		t.fd = fd;
		t.param.luma_dn_en = 1;
		t.param.chroma_dn_en = 0;
		t.param.nr_str_y_3d = 16;
		t.param.nr_str_y_2d = 0;
		t.param.motion_level_th_y_k1 = 20;
		t.param.motion_level_th_y_k2 = 30;
		st_ioc(VPE_IOC_SET_TMNR_MTN_BUF, &b);
		st_ioc(VPE_IOC_SET_TMNR_INFO, &t);
		st_ioc(VPE_IOC_SET_TMNR_ENABLE, &on);
		memset_io(px_s, 100, PX_W * PX_H);
		memset_io(px_s + PX_W * PX_H, 0x80, PX_W * PX_H / 2);
		memset_io(px_s2, 110, PX_W * PX_H);
		memset_io(px_s2 + PX_W * PX_H, 0x80, PX_W * PX_H / 2);
		ok = !px_job(e, container, SRC_PA, 0x10);
		y0 = readb(px_d + 5 * PX_W + 9);
		ok &= !px_job(e, container, PX_SRC2, 0x10);
		y1 = readb(px_d + 5 * PX_W + 9);
		px_check(ok && y0 == 100 && y1 == 110 - 10 * (16 * 256 / 32) / 256,
			 "TMNR toward the previous source", y0, y1);
		for (ok = 1, y = 0; y < PX_H; y++)
			for (x = 0; x < PX_W; x++)
				ok &= readb(px_d + y * PX_W + x) == y1;
		px_check(ok, "TMNR all over", 0, 0);
		st_ioc(VPE_IOC_SET_TMNR_ENABLE, &off);
		ok = !px_job(e, container, PX_SRC2, 0x10);
		px_check(ok && readb(px_d) == 110, "TMNR off", readb(px_d), 0);
	}

	/*
	 * the default bitmap mask (SET_MASK_BITMAP_INFO): a 64 x 32 map of a
	 * 128 x 64 job, kflow's bitmap_step 0 (an entry 2x2 pixels), 2 bits an
	 * entry (16 a word, rows of 64 / 4 bytes): the hit entries' pixels in
	 * palette 1
	 */
	{
		mask_bitmap_t bm = { .fd = fd, .bitmap_en = 1, .bitmap_did = 0, .bitmap_width = 64,
				     .bitmap_height = 32, .bitmap_addr = PX_BMP };
		u8 __iomem *m = ioremap(PX_BMP, 0x1000);

		px_fill422(px_s, PX_W, PX_H, px_y, px_cb, px_cr);
		if (m) {
			memset_io(m, 0, 16 * 32);
			for (y = 4; y < 6; y++)
				for (x = 8; x < 12; x++)
					writeb(readb(m + y * 16 + x / 4) | 1 << (x % 4 * 2),
					       m + y * 16 + x / 4);
			iounmap(m);
		}
		st_ioc(VPE_IOC_SET_MASK_BITMAP_INFO, &bm);
		ok = !px_job(e, container, SRC_PA, 0x20);
		px_check(ok && !px_diff(w_bmp), "the default bitmap mask", ok, 0);
		bm.bitmap_en = 0;
		st_ioc(VPE_IOC_SET_MASK_BITMAP_INFO, &bm);
	}

	/* motion detection in em jobs */
	px_md(e, container, fd);
out:
	pr_info("kflow_vpe68_selftest: pixels: %d checks, %d failed\n", px_checks, px_failed);
	if (px_s)
		iounmap(px_s);
	if (px_s2)
		iounmap(px_s2);
	if (px_p)
		iounmap(px_p);
	if (px_d)
		iounmap(px_d);
}

static int __init kflow_vpe68_selftest_init(void)
{
	void __iomem *mk = marker ? ioremap(0xFE2B0000, 0x1000) : NULL;
	struct st_job *s = kcalloc(4, sizeof(*s), GFP_KERNEL);
	u8 *sdk[4] = { NULL };
	struct video_entity_t *e = NULL;
	void *container = NULL;
	int i, j, ok = 0, fail = 0, timeouts = 0;

	unsigned int fds[4] = { 0 };

	if (chain < 1 || chain > 4)
		chain = 1;
	for (j = 0; j < chain; j++)
		fds[j] = em_alloc_fd(TYPE_VPE, 0, 0, j);	/* what gs does */
	em_get_entity_info_by_fd(EM_FD(TYPE_VPE, 0, 0, 0), (void **)&e, &container);
	if (!e || !s) {
		pr_err("kflow_vpe68_selftest: no kflow_vpe entity\n");
		goto out;
	}
	if (feat || pixels || mdtrace) {
		kf = filp_open("/dev/kflow_vpe", O_RDWR, 0);
		if (IS_ERR(kf)) {
			pr_err("kflow_vpe68_selftest: /dev/kflow_vpe: %ld\n", PTR_ERR(kf));
			kf = NULL;
			goto out;
		}
	}
	for (j = 0; j < 4; j++) {
		sdk[j] = kzalloc(SDK_JOB_SIZE, GFP_KERNEL);
		if (!sdk[j])
			goto out;
	}
	if (mdtrace) {
		px_mdtrace(e, container, mk);
		goto out;
	}
	if (pixels) {
		px_all(e, container);
		goto out;
	}
	rs = seed ? seed : 1;
	for (i = 0; i < n; i++) {
		void *root;

		for (j = 0; j < chain; j++) {
			gen(&s[j], e, j);
			if (kf)
				gen_feat(&s[j], st_ioc);
			s[j].job.container = container;
			s[j].job.next_job = j + 1 < chain ? &s[j + 1].job : NULL;
		}
		if (vendor) {
			for (j = 0; j < chain; j++) {
				to_sdk(sdk[j], &s[j].job);
				((struct video_entity_job_t *)sdk[j])->next_job =
					j + 1 < chain ? (void *)sdk[j + 1] : NULL;
			}
			root = sdk[0];
		} else {
			root = &s[0].job;
		}
		if (mk)
			writel(i, mk);
		reinit_completion(&root_done);
		if (e->ops->putjob(root)) {
			pr_info("C %d putjob refused\n", i);
			fail++;
			continue;
		}
		if (!wait_for_completion_timeout(&root_done, 2 * HZ)) {
			pr_info("C %d timeout\n", i);
			timeouts++;
			continue;
		}
		pr_info("C %d st=", i);
		for (j = 0; j < chain; j++) {
			int st = vendor ? ((struct video_entity_job_t *)sdk[j])->status : s[j].job.status;

			pr_cont("%d,", st);
			if (st == JOB_STATUS_FINISH)
				ok++;
			else
				fail++;
		}
		pr_cont("\n");
	}
	pr_info("kflow_vpe68_selftest: %d jobs finished, %d failed, %d chains timed out\n",
		ok, fail, timeouts);
out:
	for (j = 0; j < 4; j++) {
		kfree(sdk[j]);
		if (fds[j])
			em_free_fd(fds[j]);
	}
	kfree(s);
	if (kf)
		filp_close(kf, NULL);
	kf = NULL;
	if (mk)
		iounmap(mk);
	return 0;
}

static void __exit kflow_vpe68_selftest_exit(void)
{
}

module_init(kflow_vpe68_selftest_init);
module_exit(kflow_vpe68_selftest_exit);
