// SPDX-License-Identifier: GPL-2.0
/*
 * vpe_selftest.ko: on-target test of open_kdrv_vpe and open_kflow_vpe in
 * qemu-bench (nvt-engine VPE with scaler=on, which does the plain scale
 * and the background fill the NVR preview uses; see docs/vpe.md).
 *
 * Buffers are in the free HDAL memory at phys_base (0x09600000, mapped
 * write-combined): an NV12 source whose luma is the column number and
 * whose chroma is (row, column) dependent, and an NV12 destination frame.
 *
 *  1. kdrv: a fill job (no source) paints a window with palette 0;
 *  2. kdrv: a scale job halves the source into another window; both in
 *     one job group, so the group callback comes once after two fires;
 *  3. em: usr_trigger_vpe() through open_usr_proc, open_em and
 *     open_kflow_vpe: a scale job (synchronous), then a chain of two on
 *     one fd (scale + fill, src_fmt 0) with a callback, and the same on
 *     two fds (usr_push_list_vpe);
 *  4. a job kdrv refuses (misaligned window) completes with an error;
 *  5. through kflow's settings: TMNR and a mask on two jobs of one fd, a
 *     pattern image replacing the source;
 *  6. a job of two columns (with TMNR and a mask) through kdrv.
 *
 * Pixels outside the windows must stay as they were. Every check is
 * logged; insmod fails (-EINVAL) if one does not hold.
 */
#include <linux/completion.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/string.h>
#include <kdrv_videoprocess/kdrv_vpe.h>
#include <kflow_common/em.h>
#include <kflow_common/usr.h>
#include <kflow_videoprocess/vpe_ioctl.h>

static ulong phys_base = 0x09600000;
module_param(phys_base, ulong, 0444);
MODULE_PARM_DESC(phys_base, "free physical memory for the test (4 MiB)");

static int failures, checks;

#define ST_CHECK(cond) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		pr_err("vpe_selftest: line %d: %s FAILED\n", __LINE__, #cond); \
	} \
} while (0)
#define ST_EQ(a, b) do { \
	long long _a = (long long)(a), _b = (long long)(b); \
	checks++; \
	if (_a != _b) { \
		failures++; \
		pr_err("vpe_selftest: line %d: %s = %lld (%#llx), expected %lld (%#llx)\n", \
		       __LINE__, #a, _a, _a, _b, _b); \
	} \
} while (0)

#define MEM_SIZE	(4 << 20)
#define SRC_OFF		0
#define DST_OFF		(1 << 20)
#define MC_SRC_OFF	(2 << 20)
#define MC_DST_OFF	(3 << 20)
#define MTN_OFF		((3 << 20) + (512 << 10))
#define SRC_W		256
#define SRC_H		128
#define DST_W		320
#define DST_H		240
#define DST_BG		0x33	/* destination luma before the jobs */
#define DST_BG_UV	0x44

static u8 *mem;

static u8 *src_y(void) { return mem + SRC_OFF; }
static u8 *src_uv(void) { return mem + SRC_OFF + SRC_W * SRC_H; }
static u8 *dst_y(void) { return mem + DST_OFF; }
static u8 *dst_uv(void) { return mem + DST_OFF + DST_W * DST_H; }

static void fill_buffers(void)
{
	int r, c;

	for (r = 0; r < SRC_H; r++)
		for (c = 0; c < SRC_W; c++)
			src_y()[r * SRC_W + c] = c;
	for (r = 0; r < SRC_H / 2; r++)
		for (c = 0; c < SRC_W; c += 2) {
			src_uv()[r * SRC_W + c] = r;		/* U: chroma row */
			src_uv()[r * SRC_W + c + 1] = c / 2;	/* V: chroma column */
		}
	memset(dst_y(), DST_BG, DST_W * DST_H);
	memset(dst_uv(), DST_BG_UV, DST_W * DST_H / 2);
	wmb();
}

/* counts pixels of a window (frame coordinates) that differ from the expectation */
struct win {
	int x, y, w, h;
};

static int check_fill(struct win w, u8 y, u8 u, u8 v)
{
	int r, c, bad = 0;

	for (r = w.y; r < w.y + w.h; r++)
		for (c = w.x; c < w.x + w.w; c++)
			bad += dst_y()[r * DST_W + c] != y;
	for (r = w.y / 2; r < (w.y + w.h) / 2; r++)
		for (c = w.x; c < w.x + w.w; c += 2)
			bad += dst_uv()[r * DST_W + c] != u || dst_uv()[r * DST_W + c + 1] != v;
	return bad;
}

/* a halved source (nearest or averaging): luma ~2x, U ~2 chroma rows, V ~2x */
static int check_half(struct win w)
{
	int r, c, bad = 0, e;

	for (r = 0; r < w.h; r++)
		for (c = 0; c < w.w; c++) {
			e = dst_y()[(w.y + r) * DST_W + w.x + c] - 2 * c;
			bad += e < 0 || e > 2;
		}
	for (r = 0; r < w.h / 2; r++)
		for (c = 0; c < w.w; c += 2) {
			e = dst_uv()[(w.y / 2 + r) * DST_W + w.x + c] - 2 * r;
			bad += e < 0 || e > 2;
			e = dst_uv()[(w.y / 2 + r) * DST_W + w.x + c + 1] - c;
			bad += e < 0 || e > 2;
		}
	return bad;
}

/* the source (256x128) scaled to w x h: luma column ~c * 256 / w, chroma rows ~r * 128 / h */
static int check_half_rows(struct win w)
{
	int r, c, bad = 0, e;

	for (r = 0; r < w.h; r++)
		for (c = 0; c < w.w; c++) {
			e = dst_y()[(w.y + r) * DST_W + w.x + c] - c * SRC_W / w.w;
			bad += e < 0 || e > 2;
		}
	return bad;
}

/* pixels outside the given windows still hold the background */
static int check_outside(const struct win *ws, int n)
{
	int r, c, i, bad = 0;

	for (r = 0; r < DST_H; r++)
		for (c = 0; c < DST_W; c++) {
			bool in = false;

			for (i = 0; i < n; i++)
				in |= c >= ws[i].x && c < ws[i].x + ws[i].w &&
				      r >= ws[i].y && r < ws[i].y + ws[i].h;
			if (!in)
				bad += dst_y()[r * DST_W + c] != DST_BG;
		}
	return bad;
}

/* ---- 1, 2: kdrv_vpe directly ---- */

static DECLARE_COMPLETION(head_done);
static int head_cbs;

static void head_cb(struct vpe_drv_job_head *h)
{
	head_cbs++;
	complete(&head_done);
}

static void kdrv_job(struct vpe_drv_job_cfg *c, bool fill, struct win w)
{
	memset(c, 0, sizeof(*c));
	if (fill) {
		c->in.fmt = VPE_DRV_FMT_NONE;
	} else {
		c->in.fmt = VPE_DRV_YUV420_SP;
		c->in.y_addr = phys_base + SRC_OFF;
		c->in.bg.w = SRC_W;
		c->in.bg.h = SRC_H;
		c->in.crop.w = SRC_W;
		c->in.crop.h = SRC_H;
	}
	c->out[0].en = 1;
	c->out[0].fmt = VPE_DRV_YUV420_SP;
	c->out[0].y_addr = phys_base + DST_OFF;
	c->out[0].bg.w = DST_W;
	c->out[0].bg.h = DST_H;
	c->out[0].win.x = w.x;
	c->out[0].win.y = w.y;
	c->out[0].win.w = w.w;
	c->out[0].win.h = w.h;
	c->palette[0].pal_y = 0x51;
	c->palette[0].pal_cb = 0x5a;
	c->palette[0].pal_cr = 0xf0;
}

static void test_kdrv(void)
{
	static struct vpe_drv_job_cfg cfg[2];
	static struct vpe_drv_job_head head;
	struct win ws[2] = { { 16, 16, 96, 64 }, { 160, 96, 128, 64 } };
	int n;

	fill_buffers();
	kdrv_job(&cfg[0], true, ws[0]);
	kdrv_job(&cfg[1], false, ws[1]);
	ST_EQ(vpe_drv_ctl_chk_col(&cfg[0]), 1);
	ST_EQ(vpe_drv_ctl_chk_col(&cfg[1]), 1);
	ST_EQ(vpe_drv_eng_get_chip_num(), 1);
	ST_EQ(vpe_drv_eng_get_eng_num(), 1);
	vpe_drv_sca_get_src_align_tab(&n);
	ST_EQ(n, 4);
	vpe_drv_sca_get_dst_align_tab(&n);
	ST_EQ(n, 5);

	memset(&head, 0, sizeof(head));
	head.id = 0x5e1f;
	head.num = 2;
	head.job = cfg;
	head.callback = head_cb;
	reinit_completion(&head_done);
	ST_EQ(vpe_drv_ctl_put_job(&head), VPE_DRV_STS_OK);
	ST_CHECK(wait_for_completion_timeout(&head_done, 3 * HZ));
	ST_EQ(head_cbs, 1);
	ST_EQ(head.sts, VPE_DRV_STS_DONE);
	ST_EQ(cfg[0].sts, VPE_DRV_STS_DONE);
	ST_EQ(cfg[1].sts, VPE_DRV_STS_DONE);
	rmb();
	ST_EQ(check_fill(ws[0], 0x51, 0x5a, 0xf0), 0);
	ST_EQ(check_half(ws[1]), 0);
	ST_EQ(check_outside(ws, 2), 0);

	/* 4. a refused job: window x not even */
	kdrv_job(&cfg[0], false, (struct win){ 17, 16, 96, 64 });
	head.num = 1;
	reinit_completion(&head_done);
	ST_EQ(vpe_drv_ctl_chk_col(&cfg[0]), -1);
	ST_EQ(vpe_drv_ctl_put_job(&head), VPE_DRV_STS_OK);
	ST_CHECK(wait_for_completion_timeout(&head_done, 3 * HZ));
	ST_EQ(head.sts, VPE_DRV_STS_ERROR);
	ST_EQ(cfg[0].sts, VPE_DRV_STS_ERROR);
	head.num = 0;
	ST_EQ(vpe_drv_ctl_put_job(&head), VPE_DRV_STS_ERROR);
	vpe_drv_ctl_log(KFLOW_VPE, 0x5e, 0, 0, 1, 2);
}

/* ---- 3: through em (usr_trigger_vpe) ---- */

static DECLARE_COMPLETION(usr_done);
static int usr_cb_status = 99;
static unsigned int usr_cb_fd;

static int usr_cb(void *cb_info, void *user_data)
{
	usr_vpe_cb_info *ci = cb_info;

	usr_cb_status = ci->status;
	usr_cb_fd = ci->fd;
	complete(&usr_done);
	return 0;
}

static void usr_param(usr_param_vpe_t *p, usr_buffer_info_t *ib, usr_buffer_info_t *ob,
		      usr_video_frame_info_t *ii, usr_video_frame_info_t *oi, struct win w)
{
	memset(p, 0, sizeof(*p));
	p->src_rect.w = SRC_W;
	p->src_rect.h = SRC_H;
	p->dst_rect.x = w.x;
	p->dst_rect.y = w.y;
	p->dst_rect.w = w.w;
	p->dst_rect.h = w.h;
	p->p_in_frame_buffer = ib;
	p->p_out_frame_buffer = ob;
	p->p_in_frame_info = ii;
	p->p_out_frame_info = oi;
	p->uv_swap = 0;
}

static void test_em(void)
{
	static usr_param_vpe_t p[2];
	usr_buffer_info_t ib, ob;
	usr_video_frame_info_t ii, ii0, oi;
	usr_callback_func_t cbf = { .callback = usr_cb };
	struct win ws[3] = { { 32, 128, 128, 64 }, { 176, 16, 128, 64 }, { 176, 160, 96, 64 } };
	unsigned int fd, fds[2];

	fill_buffers();
	fd = usr_alloc_fd(USR_ENTITY_TYPE_VPE, 0, 0, 3);
	ST_EQ(EM_FD_TYPE(fd), TYPE_VPE);
	if (!fd)
		return;
	memset(&ib, 0, sizeof(ib));
	memset(&ob, 0, sizeof(ob));
	memset(&ii, 0, sizeof(ii));
	memset(&oi, 0, sizeof(oi));
	ib.addr_pa = phys_base + SRC_OFF;
	ib.size = SRC_W * SRC_H * 3 / 2;
	ob.addr_pa = phys_base + DST_OFF;
	ob.size = DST_W * DST_H * 3 / 2;
	ii.type = VPD_BUFTYPE_YUV420_SP;
	ii.dim.w = SRC_W;
	ii.dim.h = SRC_H;
	oi.type = VPD_BUFTYPE_YUV420_SP;
	oi.dim.w = DST_W;
	oi.dim.h = DST_H;

	/* synchronous scale */
	usr_param(&p[0], &ib, &ob, &ii, &oi, ws[0]);
	ST_EQ(usr_trigger_vpe(fd, &p[0]), 0);
	rmb();
	ST_EQ(check_half(ws[0]), 0);

	/*
	 * A chain of two on one fd (usr_trigger_vpe ->next) with a callback:
	 * a scale and a fill (source type unknown); each job must get its
	 * own properties.
	 */
	fill_buffers();
	ii0 = ii;
	ii0.type = VPD_BUFTYPE_UNKNOWN;
	usr_param(&p[0], &ib, &ob, &ii, &oi, ws[1]);
	usr_param(&p[1], &ib, &ob, &ii0, &oi, ws[2]);
	p[0].p_cb_func = &cbf;
	p[1].p_cb_func = &cbf;
	p[0].next = &p[1];
	reinit_completion(&usr_done);
	ST_EQ(usr_trigger_vpe(fd, &p[0]), 0);
	ST_CHECK(wait_for_completion_timeout(&usr_done, 3 * HZ));
	ST_EQ(usr_cb_status, JOB_STATUS_FINISH);
	ST_EQ(usr_cb_fd, fd);
	rmb();
	ST_EQ(check_half(ws[1]), 0);
	ST_EQ(check_fill(ws[2], 0x10, 0x80, 0x80), 0);
	ST_EQ(check_outside(ws + 1, 2), 0);
	p[0].next = NULL;

	/* the same group on two fds (usr_push_list_vpe) */
	fill_buffers();
	fds[0] = fd;
	fds[1] = usr_alloc_fd(USR_ENTITY_TYPE_VPE, 0, 0, 4);
	ST_EQ(EM_FD_TYPE(fds[1]), TYPE_VPE);
	reinit_completion(&usr_done);
	ST_EQ(usr_push_list_vpe(fds, p, 2), 0);
	ST_CHECK(wait_for_completion_timeout(&usr_done, 3 * HZ));
	ST_EQ(usr_cb_status, JOB_STATUS_FINISH);
	ST_EQ(usr_cb_fd, fd);
	rmb();
	ST_EQ(check_half(ws[1]), 0);
	/* kflow's palette 0 is black (10 80 80) until VPE_IOC_SET_PALETTE_INFO */
	ST_EQ(check_fill(ws[2], 0x10, 0x80, 0x80), 0);
	ST_EQ(check_outside(ws + 1, 2), 0);

	/* a window kdrv refuses: the em job fails */
	usr_param(&p[0], &ib, &ob, &ii, &oi, (struct win){ 33, 16, 128, 64 });
	ST_CHECK(usr_trigger_vpe(fd, &p[0]) < 0);

	/*
	 * TMNR through kflow's settings: two jobs on one fd; the first has no
	 * reference (source as reference), the second the first one's source
	 * (dump_info shows it after the test: 0x09600000). The model does no filtering: the pictures
	 * are just scaled.
	 */
	{
		fd_en_info_t en = { .fd = (int)fd, .enable = 1 };
		fd_tmnr_buf_info_t mb = { .fd = (int)fd, .pbuf_addr = phys_base + MTN_OFF,
					  .pbuf_size = 0x10000 };
		mask_win_t mw = { .fd = (int)fd, .mask_idx = 0, .enable = 1,
				  .mask_area = VPE_MASK_INSIDE,
				  .point = { { 8, 8 }, { 72, 8 }, { 72, 40 }, { 8, 40 } } };
		mask_param_t mp = { .fd = (int)fd, .mask_idx = 0, .alpha = 256, .pal_sel = 1 };

		ST_EQ(vpe_module_set(VPE_IOC_SET_TMNR_MTN_BUF, (unsigned long)&mb), 0);
		ST_EQ(vpe_module_set(VPE_IOC_SET_TMNR_ENABLE, (unsigned long)&en), 0);
		ST_EQ(vpe_module_set(VPE_IOC_SET_MASK_WIN_INFO, (unsigned long)&mw), 0);
		ST_EQ(vpe_module_set(VPE_IOC_SET_MASK_PARAM_INFO, (unsigned long)&mp), 0);
		fill_buffers();
		usr_param(&p[0], &ib, &ob, &ii, &oi, ws[0]);
		ST_EQ(usr_trigger_vpe(fd, &p[0]), 0);
		ST_EQ(usr_trigger_vpe(fd, &p[0]), 0);
		rmb();
		ST_EQ(check_half(ws[0]), 0);
		mw.enable = 0;
		ST_EQ(vpe_module_set(VPE_IOC_SET_MASK_WIN_INFO, (unsigned long)&mw), 0);
		/* TMNR stays on: /proc/kflow_vpe/dump_info shows the fd's reference */
	}

	/* a pattern image instead of the source: the right half, top quarter */
	{
		pat_img_info_t pi = { .index = 1, .type = VPD_BUFTYPE_YUV420_SP,
				      .buf_addr = phys_base + SRC_OFF, .buf_size = SRC_W * SRC_H * 3 / 2,
				      .width = SRC_W, .height = SRC_H };
		pat_img_sel_info_t ps = { .fd = (int)fd, .index = 1, .x = 50, .y = 0, .w = 40, .h = 50 };
		struct win pw = { 160, 0, 128, 120 };

		ST_EQ(vpe_module_set(VPE_IOC_SET_PATTERN_IMAGE, (unsigned long)&pi), 0);
		ST_EQ(vpe_module_set(VPE_IOC_SET_PATTERN_SEL, (unsigned long)&ps), 0);
		fill_buffers();
		usr_param(&p[0], &ib, &ob, &ii, &oi, ws[0]);
		ST_EQ(usr_trigger_vpe(fd, &p[0]), 0);
		rmb();
		ST_EQ(check_half_rows(pw), 0);
		ST_EQ(check_outside(&pw, 1), 0);
		ps.index = VPE_PATTERN_SEL_DISABLE;
		ST_EQ(vpe_module_set(VPE_IOC_SET_PATTERN_SEL, (unsigned long)&ps), 0);
	}

	usr_free_fd(fds[1]);
	usr_free_fd(fd);
}

/*
 * Columns: a 2560-wide source (more than one column) halved into a
 * 1280-wide window. qemu-bench's model scales once from the registers at
 * the end of the list (the last column's), so the pixels are checked
 * only with model_columns=1 (a model that runs every segment).
 */
static int model_columns;
module_param(model_columns, int, 0444);
MODULE_PARM_DESC(model_columns, "1: the VPE model does columns, check their pixels");

#define MC_SRC_W	2560
#define MC_SRC_H	64
#define MC_DST_W	1280
#define MC_DST_H	64

static void test_columns(void)
{
	static struct vpe_drv_job_cfg cfg;
	static struct vpe_drv_job_head head;
	u8 *sy = mem + MC_SRC_OFF, *suv = sy + MC_SRC_W * MC_SRC_H;
	u8 *dy = mem + MC_DST_OFF, *duv = dy + MC_DST_W * MC_DST_H;
	int r, c, e, bad = 0;

	for (r = 0; r < MC_SRC_H; r++)
		for (c = 0; c < MC_SRC_W; c++)
			sy[r * MC_SRC_W + c] = (c >> 2) & 0xff;
	for (r = 0; r < MC_SRC_H / 2; r++)
		for (c = 0; c < MC_SRC_W; c += 2) {
			suv[r * MC_SRC_W + c] = r;
			suv[r * MC_SRC_W + c + 1] = (c >> 3) & 0xff;
		}
	memset(dy, DST_BG, MC_DST_W * MC_DST_H);
	memset(duv, DST_BG_UV, MC_DST_W * MC_DST_H / 2);
	wmb();

	memset(&cfg, 0, sizeof(cfg));
	cfg.in.fmt = VPE_DRV_YUV420_SP;
	cfg.in.y_addr = phys_base + MC_SRC_OFF;
	cfg.in.bg.w = cfg.in.crop.w = MC_SRC_W;
	cfg.in.bg.h = cfg.in.crop.h = MC_SRC_H;
	cfg.out[0].en = 1;
	cfg.out[0].fmt = VPE_DRV_YUV420_SP;
	cfg.out[0].y_addr = phys_base + MC_DST_OFF;
	cfg.out[0].bg.w = cfg.out[0].win.w = MC_DST_W;
	cfg.out[0].bg.h = cfg.out[0].win.h = MC_DST_H;
	ST_EQ(vpe_drv_ctl_chk_col(&cfg), 2);

	/* with TMNR and a mask, as far as kdrv's checks go */
	cfg.tmnr.en = 1;
	cfg.tmnr.src_as_ref = 1;
	cfg.tmnr.mtn_addr = phys_base + MTN_OFF;
	cfg.tmnr.mtn_size = 2 * (MC_SRC_H / 8) * 32 - 1;
	ST_EQ(vpe_drv_ctl_chk_col(&cfg), -1);		/* motion buffer too small */
	cfg.tmnr.mtn_size++;
	ST_EQ(vpe_drv_ctl_chk_col(&cfg), 2);
	cfg.mask.win[0].en = 1;
	cfg.mask.win[0].alpha = 128;

	memset(&head, 0, sizeof(head));
	head.id = 0xc01;
	head.num = 1;
	head.job = &cfg;
	head.callback = head_cb;
	reinit_completion(&head_done);
	ST_EQ(vpe_drv_ctl_put_job(&head), VPE_DRV_STS_OK);
	ST_CHECK(wait_for_completion_timeout(&head_done, 3 * HZ));
	ST_EQ(head.sts, VPE_DRV_STS_DONE);
	if (!model_columns)
		return;
	rmb();
	/* halved horizontally: luma (2c >> 2), V (2c >> 3); U the chroma row */
	for (r = 0; r < MC_DST_H; r++)
		for (c = 0; c < MC_DST_W; c++) {
			e = dy[r * MC_DST_W + c] - (((2 * c) >> 2) & 0xff);
			if ((e < -1 || e > 1) && bad < 6)
				pr_err("vpe_selftest: column job: Y(%d, %d) = %u, expected ~%u\n", c, r,
				       dy[r * MC_DST_W + c], ((2 * c) >> 2) & 0xff);
			bad += e < -1 || e > 1;
		}
	for (r = 0; r < MC_DST_H / 2; r++)
		for (c = 0; c < MC_DST_W; c += 2) {
			e = duv[r * MC_DST_W + c] - r;		/* same height: the row */
			bad += e < 0 || e > 1;
			e = duv[r * MC_DST_W + c + 1] - (((2 * c) >> 3) & 0xff);
			bad += e < -1 || e > 1;
		}
	ST_EQ(bad, 0);
}

static int __init vpe_selftest_init(void)
{
	mem = memremap(phys_base, MEM_SIZE, MEMREMAP_WC);
	if (!mem) {
		pr_err("vpe_selftest: cannot map %#lx\n", phys_base);
		return -ENOMEM;
	}
	test_kdrv();
	test_em();
	test_columns();
	memunmap(mem);
	pr_info("vpe_selftest: %d checks, %d failed\n", checks, failures);
	return failures ? -EINVAL : 0;
}

static void __exit vpe_selftest_exit(void)
{
}

module_init(vpe_selftest_init);
module_exit(vpe_selftest_exit);

MODULE_DESCRIPTION("on-target test of open_kdrv_vpe and open_kflow_vpe");
MODULE_LICENSE("GPL");
