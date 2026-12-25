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
 *  6. a job of two columns (with TMNR, and a mask across their seam)
 *     through kdrv;
 *  7. with pixels=1, the model's pre-scaler work through kdrv: rotation,
 *     flips and masks (inside, outside, outline, alpha, mosaic; on a
 *     flipped job) pixel for pixel, a 16x2-tiled source and a "420HEVC"
 *     output, TMNR and its motion buffer, sharpening, MRNR and range
 *     conversion by their effect;
 *  8. with model_columns=1, the column job H-flipped (the whole window
 *     mirrored) and a turned job of two columns (512 lines a column).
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

/*
 * a window filled with (y, u, v): the chroma pairs Cr first, HDAL's YUV420
 * being NV21 on NA51103 / NA51068 (the NT9832x SDK's vendor_common.h)
 */
static int check_fill(struct win w, u8 y, u8 u, u8 v)
{
	int r, c, bad = 0;

	for (r = w.y; r < w.y + w.h; r++)
		for (c = w.x; c < w.x + w.w; c++)
			bad += dst_y()[r * DST_W + c] != y;
	for (r = w.y / 2; r < (w.y + w.h) / 2; r++)
		for (c = w.x; c < w.x + w.w; c += 2)
			bad += dst_uv()[r * DST_W + c] != v || dst_uv()[r * DST_W + c + 1] != u;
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

/* check_half() but for the part m of the window (window coordinates) */
static int check_half_outside(struct win w, struct win m)
{
	int r, c, bad = 0, e;

	for (r = 0; r < w.h; r++)
		for (c = 0; c < w.w; c++) {
			if (c >= m.x && c < m.x + m.w && r >= m.y && r < m.y + m.h)
				continue;
			e = dst_y()[(w.y + r) * DST_W + w.x + c] - 2 * c;
			bad += e < 0 || e > 2;
		}
	for (r = 0; r < w.h / 2; r++)
		for (c = 0; c < w.w; c += 2) {
			if (c >= m.x && c < m.x + m.w && 2 * r >= m.y && 2 * r < m.y + m.h)
				continue;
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
		/*
		 * the mask, (8, 8)..(72, 40) of the source, halved: (4, 4)
		 * 32x16 of the window in kflow's palette 1 (black); the rest
		 * the halved source (the reference is the same picture: TMNR
		 * leaves it)
		 */
		ST_EQ(check_fill((struct win){ ws[0].x + 4, ws[0].y + 4, 32, 16 },
				 0x10, 0x80, 0x80), 0);
		ST_EQ(check_half_outside(ws[0], (struct win){ 4, 4, 32, 16 }), 0);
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

/*
 * A turned job of two columns: a 96 x 640 source turned clockwise 1:1
 * into 640 x 96 (the turned picture 640 wide, a column 512 at most):
 * pixel (x, y) of the window is the source's (y, 639 - x), exactly.
 */
#define RC_SW	96
#define RC_SH	640

static u8 rc_y(int x, int y) { return (x * 3 + y * 7) & 0xff; }

static void test_rot_columns(void)
{
	static struct vpe_drv_job_cfg cfg;
	static struct vpe_drv_job_head head;
	u8 *sy = mem + MC_SRC_OFF, *dy = mem + MC_DST_OFF;
	int x, y, bad = 0;

	for (y = 0; y < RC_SH; y++)
		for (x = 0; x < RC_SW; x++)
			sy[y * RC_SW + x] = rc_y(x, y);
	memset(sy + RC_SW * RC_SH, 0x80, RC_SW * RC_SH / 2);
	memset(dy, 0, RC_SH * RC_SW * 3 / 2);
	wmb();
	memset(&cfg, 0, sizeof(cfg));
	cfg.in.fmt = VPE_DRV_YUV420_SP;
	cfg.in.y_addr = phys_base + MC_SRC_OFF;
	cfg.in.bg.w = cfg.in.crop.w = RC_SW;
	cfg.in.bg.h = cfg.in.crop.h = RC_SH;
	cfg.in.rot = VPE_DRV_ROT_CW;
	cfg.out[0].en = 1;
	cfg.out[0].fmt = VPE_DRV_YUV420_SP;
	cfg.out[0].y_addr = phys_base + MC_DST_OFF;
	cfg.out[0].bg.w = cfg.out[0].win.w = RC_SH;
	cfg.out[0].bg.h = cfg.out[0].win.h = RC_SW;
	ST_EQ(vpe_drv_ctl_chk_col(&cfg), 2);
	memset(&head, 0, sizeof(head));
	head.id = 0xc02;
	head.num = 1;
	head.job = &cfg;
	head.callback = head_cb;
	reinit_completion(&head_done);
	ST_EQ(vpe_drv_ctl_put_job(&head), VPE_DRV_STS_OK);
	ST_CHECK(wait_for_completion_timeout(&head_done, 3 * HZ));
	ST_EQ(head.sts, VPE_DRV_STS_DONE);
	rmb();
	for (y = 0; y < RC_SW; y++)
		for (x = 0; x < RC_SH; x++) {
			u8 want = rc_y(y, RC_SH - 1 - x);

			if (dy[y * RC_SH + x] != want && bad < 6)
				pr_err("vpe_selftest: turned column job: Y(%d, %d) = %u, expected %u\n",
				       x, y, dy[y * RC_SH + x], want);
			bad += dy[y * RC_SH + x] != want;
		}
	ST_EQ(bad, 0);
}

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
	/*
	 * the mask: source (1216, 16)..(1344, 48), across the columns'
	 * seam (kflow_vpe's lines, clockwise), opaque in palette 0
	 */
	{
		static const int pt[4][2] = { { 1216, 16 }, { 1344, 16 }, { 1344, 48 }, { 1216, 48 } };
		int i;

		for (i = 0; i < 4; i++) {
			const int *a = pt[i], *b = pt[(i + 1) & 3];

			cfg.mask.win[0].line[i].a = a[1] - b[1];
			cfg.mask.win[0].line[i].b = b[0] - a[0];
			cfg.mask.win[0].line[i].c = a[0] * b[1] - a[1] * b[0];
		}
	}
	cfg.mask.win[0].en = 1;
	cfg.mask.win[0].alpha = 256;
	cfg.palette[0].pal_y = 0x51;
	cfg.palette[0].pal_cb = 0x5a;
	cfg.palette[0].pal_cr = 0xf0;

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
	/*
	 * halved horizontally: luma (2c >> 2), V (2c >> 3); U the chroma
	 * row; the mask (608, 16)..(672, 48) in palette 0, its left and right
	 * edges give or take a pixel or two (the model ignores the phase)
	 */
#define MC_NEAR_MASK(c, r)	((c) >= 606 && (c) < 674 && (r) >= 16 && (r) < 48)
	for (r = 0; r < MC_DST_H; r++)
		for (c = 0; c < MC_DST_W; c++) {
			if (MC_NEAR_MASK(c, r)) {
				if (c >= 610 && c < 670)
					bad += dy[r * MC_DST_W + c] != 0x51;
				continue;
			}
			e = dy[r * MC_DST_W + c] - (((2 * c) >> 2) & 0xff);
			if ((e < -1 || e > 1) && bad < 6)
				pr_err("vpe_selftest: column job: Y(%d, %d) = %u, expected ~%u\n", c, r,
				       dy[r * MC_DST_W + c], ((2 * c) >> 2) & 0xff);
			bad += e < -1 || e > 1;
		}
	for (r = 0; r < MC_DST_H / 2; r++)
		for (c = 0; c < MC_DST_W; c += 2) {
			if (MC_NEAR_MASK(c, 2 * r)) {
				if (c >= 610 && c < 670)
					bad += duv[r * MC_DST_W + c] != 0xf0 ||	/* Cr */
					       duv[r * MC_DST_W + c + 1] != 0x5a;	/* Cb */
				continue;
			}
			e = duv[r * MC_DST_W + c] - r;		/* same height: the row */
			bad += e < 0 || e > 1;
			e = duv[r * MC_DST_W + c + 1] - (((2 * c) >> 3) & 0xff);
			bad += e < -1 || e > 1;
		}
	ST_EQ(bad, 0);

	/*
	 * the same H-flipped: kdrv gives the crop and plans the columns in
	 * the mirrored picture, so the whole window is the mirror: luma
	 * ((2559 - 2c) >> 2), V of the pair (2558 - 2c); the mask (on the
	 * picture, mirrored with it) is where it was, as it is symmetric
	 */
	memset(dy, DST_BG, MC_DST_W * MC_DST_H);
	memset(duv, DST_BG_UV, MC_DST_W * MC_DST_H / 2);
	wmb();
	cfg.in.flip = VPE_DRV_FLIP_H;
	reinit_completion(&head_done);
	ST_EQ(vpe_drv_ctl_put_job(&head), VPE_DRV_STS_OK);
	ST_CHECK(wait_for_completion_timeout(&head_done, 3 * HZ));
	ST_EQ(head.sts, VPE_DRV_STS_DONE);
	rmb();
	bad = 0;
	for (r = 0; r < MC_DST_H; r++)
		for (c = 0; c < MC_DST_W; c++) {
			if (MC_NEAR_MASK(c, r))
				continue;
			e = dy[r * MC_DST_W + c] - (((2559 - 2 * c) >> 2) & 0xff);
			if ((e < -1 || e > 1) && bad < 6)
				pr_err("vpe_selftest: H-flipped column job: Y(%d, %d) = %u, expected ~%u\n",
				       c, r, dy[r * MC_DST_W + c], ((2559 - 2 * c) >> 2) & 0xff);
			bad += e < -1 || e > 1;
		}
	for (r = 0; r < MC_DST_H / 2; r++)
		for (c = 0; c < MC_DST_W; c += 2) {
			if (MC_NEAR_MASK(c, 2 * r))
				continue;
			e = duv[r * MC_DST_W + c + 1] - (((2558 - 2 * c) >> 3) & 0xff);
			bad += e < -1 || e > 1;
		}
	ST_EQ(bad, 0);
	cfg.in.flip = 0;
	test_rot_columns();
}

/*
 * 7. The pre-scaler work through kdrv, checked against the model's
 * definitions (qemu-bench's nvt-vpe-pix.c.inc, docs/novatek.md "VPE
 * pixel work"): rotation and flips and the masks pixel for pixel, TMNR,
 * sharpening, MRNR and range conversion by their effect. Needs the
 * pixel model: pixels=1.
 */
static int pixels;
module_param(pixels, int, 0444);
MODULE_PARM_DESC(pixels, "1: check the VPE model's rotation, masks and filters");

#define F_SRC_OFF	(2 << 20)
#define F_REF_OFF	((2 << 20) + (256 << 10))
#define F_REFW_OFF	((2 << 20) + (512 << 10))
#define F_DST_OFF	(3 << 20)
#define F_SW		128		/* the source picture */
#define F_SH		96
#define F_W		64		/* the window, 1:1 */

static u8 *f_src(void) { return mem + F_SRC_OFF; }
static u8 *f_dst(void) { return mem + F_DST_OFF; }

/* an asymmetric pattern: luma, and the chroma of pair (cx, cy) */
static u8 f_y(int x, int y) { return (x * 5 + y * 3 + ((x * y) & 7)) & 0xff; }
static u8 f_u(int cx, int cy) { return (cx * 7 + cy * 11) & 0xff; }
static u8 f_v(int cx, int cy) { return (cx * 3 + cy * 13 + 64) & 0xff; }

static void f_fill(u8 *b, int w, int h, u8 (*fy)(int, int))
{
	int x, y;

	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++)
			b[y * w + x] = fy(x, y);
	for (y = 0; y < h / 2; y++)
		for (x = 0; x < w; x += 2) {			/* NV21: Cr, Cb */
			b[w * h + y * w + x] = f_v(x / 2, y);
			b[w * h + y * w + x + 1] = f_u(x / 2, y);
		}
}

/*
 * (Y, Cb, Cr) of pixel (x, y) of a 4:2:0 picture as NA51103 / NA51068 hold
 * HDAL's YUV420: the pairs Cr first (NV21, the NT9832x SDK's
 * vendor_common.h), what the palette and mask colours are drawn in
 */
static void f_px(const u8 *b, int w, int h, int x, int y, u8 *p)
{
	p[0] = b[y * w + x];
	p[1] = b[w * h + (y / 2) * w + (x & ~1) + 1];
	p[2] = b[w * h + (y / 2) * w + (x & ~1)];
}

static struct vpe_drv_job_cfg f_cfg;

/* the crop (x, y) F_W x F_W of the source 1:1 into a F_W x F_W frame */
static void f_job(int cx, int cy)
{
	memset(&f_cfg, 0, sizeof(f_cfg));
	f_cfg.in.fmt = VPE_DRV_YUV420_SP;
	f_cfg.in.y_addr = phys_base + F_SRC_OFF;
	f_cfg.in.bg.w = F_SW;
	f_cfg.in.bg.h = F_SH;
	f_cfg.in.crop.x = cx;
	f_cfg.in.crop.y = cy;
	f_cfg.in.crop.w = F_W;
	f_cfg.in.crop.h = F_W;
	f_cfg.out[0].en = 1;
	f_cfg.out[0].fmt = VPE_DRV_YUV420_SP;
	f_cfg.out[0].y_addr = phys_base + F_DST_OFF;
	f_cfg.out[0].bg.w = f_cfg.out[0].win.w = F_W;
	f_cfg.out[0].bg.h = f_cfg.out[0].win.h = F_W;
	f_cfg.palette[1].pal_y = 0xa0;
	f_cfg.palette[1].pal_cb = 0xf0;
	f_cfg.palette[1].pal_cr = 0x30;
}

static int f_run(void)
{
	static struct vpe_drv_job_head head;

	memset(f_dst(), 0xee, F_W * F_W * 3 / 2);
	wmb();
	memset(&head, 0, sizeof(head));
	head.id = 0xfea;
	head.num = 1;
	head.job = &f_cfg;
	head.callback = head_cb;
	reinit_completion(&head_done);
	if (vpe_drv_ctl_put_job(&head) != VPE_DRV_STS_OK ||
	    !wait_for_completion_timeout(&head_done, 3 * HZ) ||
	    head.sts != VPE_DRV_STS_DONE)
		return -1;
	rmb();
	return 0;
}

/*
 * Pixels of the output that differ from want(x, y): Y everywhere, the
 * chroma pair at even (x, y) from the pixel it stands for.
 */
static int f_diff(void (*want)(int x, int y, u8 *p))
{
	int x, y, bad = 0;
	u8 p[3], q[3];

	for (y = 0; y < F_W; y++)
		for (x = 0; x < F_W; x++) {
			want(x, y, p);
			f_px(f_dst(), F_W, F_W, x, y, q);
			bad += q[0] != p[0];
			if (!(x & 1) && !(y & 1))
				bad += q[1] != p[1] || q[2] != p[2];
		}
	return bad;
}

static int f_cx, f_cy;		/* the crop of the job checked */

static void w_cw(int x, int y, u8 *p)	/* turned clockwise: (y, 63 - x) */
{
	f_px(f_src(), F_SW, F_SH, f_cx + y, f_cy + F_W - 1 - x, p);
}

static void w_ccw(int x, int y, u8 *p)
{
	f_px(f_src(), F_SW, F_SH, f_cx + F_W - 1 - y, f_cy + x, p);
}

static void w_hflip(int x, int y, u8 *p)
{
	f_px(f_src(), F_SW, F_SH, f_cx + F_W - 1 - x, f_cy + y, p);
}

static void w_vflip(int x, int y, u8 *p)
{
	f_px(f_src(), F_SW, F_SH, f_cx + x, f_cy + F_W - 1 - y, p);
}

/* masks: the rectangle [8, 40) x [4, 20) of the crop, in source coordinates */
#define M_X0	8
#define M_Y0	4
#define M_X1	40
#define M_Y1	20
static int f_area, f_alpha, f_mosaic;

static bool m_in(int x, int y)
{
	return x >= M_X0 && x < M_X1 && y >= M_Y0 && y < M_Y1;
}

static void w_mask(int x, int y, u8 *p)
{
	static const u8 pal[3] = { 0xa0, 0xf0, 0x30 };
	bool in = m_in(x, y), hit;
	u8 m[3];
	int k;

	f_px(f_src(), F_SW, F_SH, f_cx + x, f_cy + y, p);
	hit = f_area == 1 ? !in : f_area == 2 ?
		in && (!m_in(x - 1, y) || !m_in(x + 1, y) || !m_in(x, y - 1) || !m_in(x, y + 1)) :
		in;
	if (!hit)
		return;
	if (f_mosaic) {
		/* 8x4 blocks on the source picture's grid, each its mean */
		int bx = (f_cx + x) / 8 * 8, by = (f_cy + y) / 4 * 4, i, j;
		unsigned int sum[3] = { 0, 0, 0 };
		u8 q[3];

		for (j = 0; j < 4; j++)
			for (i = 0; i < 8; i++) {
				f_px(f_src(), F_SW, F_SH, bx + i, by + j, q);
				for (k = 0; k < 3; k++)
					sum[k] += q[k];
			}
		for (k = 0; k < 3; k++)
			m[k] = (sum[k] + 16) / 32;
	} else {
		memcpy(m, pal, 3);
	}
	for (k = 0; k < 3; k++)
		p[k] = (m[k] * f_alpha + p[k] * (256 - f_alpha) + 128) >> 8;
}

static void w_mask_hflip(int x, int y, u8 *p)
{
	w_mask(F_W - 1 - x, y, p);
}

/* the crop as it is (an identity job) */
static void w_id(int x, int y, u8 *p)
{
	f_px(f_src(), F_SW, F_SH, f_cx + x, f_cy + y, p);
}

/* ... of the raster copy of a tiled source (kept at F_REFW_OFF) */
static void w_tiled(int x, int y, u8 *p)
{
	f_px(mem + F_REFW_OFF, F_SW, F_SH, f_cx + x, f_cy + y, p);
}

/*
 * NV12 to (tile) or from the H.265 decoder's 16x2 tiles: a line of 2 w
 * bytes two rows, 32-byte tiles of 16 bytes of the upper row then 16 of
 * the lower, the CbCr the same after w h
 */
static void t16x2(const u8 *from, u8 *to, int w, int h, bool tile)
{
	int base, rows, r, t;

	for (base = 0, rows = h; base <= w * h; base += w * h, rows = h / 2)
		for (r = 0; r < rows; r++)
			for (t = 0; t < w / 16; t++) {
				int o = base + (r / 2) * 2 * w + t * 32 + (r % 2) * 16;
				int q = base + r * w + t * 16;

				if (tile)
					memcpy(to + o, from + q, 16);
				else
					memcpy(to + q, from + o, 16);
			}
}

/* kflow_vpe's lines of a clockwise quadrilateral (source coordinates) */
static void f_lines(struct vpe_drv_mask_win *w, const int pt[4][2], int area)
{
	int i;

	for (i = 0; i < 4; i++) {
		const int *a = pt[i], *b = pt[(i + 1) & 3];

		w->line[i].a = a[1] - b[1];
		w->line[i].b = b[0] - a[0];
		w->line[i].c = a[0] * b[1] - a[1] * b[0];
		w->line[i].outside = area == 1;
	}
}

static void f_mask_job(int area, int alpha, int mosaic)
{
	const int pt[4][2] = { { f_cx + M_X0, f_cy + M_Y0 }, { f_cx + M_X1, f_cy + M_Y0 },
			       { f_cx + M_X1, f_cy + M_Y1 }, { f_cx + M_X0, f_cy + M_Y1 } };
	struct vpe_drv_mask_win *w = &f_cfg.mask.win[0];

	f_job(f_cx, f_cy);
	w->en = 1;
	w->pal_sel = 1;
	w->area = area;
	w->alpha = alpha;
	w->mosaic_en = mosaic;
	f_cfg.mask.mosaic_blk_w = 8;
	f_cfg.mask.mosaic_blk_h = 4;
	f_lines(w, pt, area);
	f_area = area;
	f_alpha = alpha;
	f_mosaic = mosaic;
}

static void test_features(void)
{
	u8 *ref = mem + F_REF_OFF, *refw = mem + F_REFW_OFF, *d = f_dst();
	int x, y, i, last = -1, ok;

	if (!pixels)
		return;
	f_fill(f_src(), F_SW, F_SH, f_y);
	wmb();
	f_cx = 16;
	f_cy = 8;

	/* rotation and flips */
	f_job(f_cx, f_cy);
	f_cfg.in.rot = VPE_DRV_ROT_CW;
	ST_EQ(f_run(), 0);
	ST_EQ(f_diff(w_cw), 0);
	f_job(f_cx, f_cy);
	f_cfg.in.rot = VPE_DRV_ROT_CCW;
	ST_EQ(f_run(), 0);
	ST_EQ(f_diff(w_ccw), 0);
	f_job(f_cx, f_cy);
	f_cfg.in.flip = VPE_DRV_FLIP_H;
	ST_EQ(f_run(), 0);
	ST_EQ(f_diff(w_hflip), 0);
	f_job(f_cx, f_cy);
	f_cfg.in.flip = VPE_DRV_FLIP_V;
	ST_EQ(f_run(), 0);
	ST_EQ(f_diff(w_vflip), 0);

	/* masks: inside, outside, the outline, alpha, mosaic */
	f_mask_job(0, 256, 0);
	ST_EQ(f_run(), 0);
	ST_EQ(f_diff(w_mask), 0);
	f_mask_job(1, 256, 0);
	ST_EQ(f_run(), 0);
	ST_EQ(f_diff(w_mask), 0);
	f_mask_job(2, 256, 0);
	ST_EQ(f_run(), 0);
	ST_EQ(f_diff(w_mask), 0);
	f_mask_job(0, 96, 0);
	ST_EQ(f_run(), 0);
	ST_EQ(f_diff(w_mask), 0);
	f_mask_job(0, 256, 1);
	ST_EQ(f_run(), 0);
	ST_EQ(f_diff(w_mask), 0);
	/* on an H-flipped job the mask stays on what it covers */
	f_mask_job(0, 256, 0);
	f_cfg.in.flip = VPE_DRV_FLIP_H;
	ST_EQ(f_run(), 0);
	ST_EQ(f_diff(w_mask_hflip), 0);

	/*
	 * tiles: the source in the H.265 decoder's 16x2 tiles (a line of
	 * two rows as 32-byte tiles of 16 bytes each), and an output in them
	 * ("420HEVC"): the plain picture both ways
	 */
	f_fill(mem + F_REFW_OFF, F_SW, F_SH, f_y);
	t16x2(mem + F_REFW_OFF, f_src(), F_SW, F_SH, true);
	wmb();
	f_job(f_cx, f_cy);
	f_cfg.in.fmt = VPE_DRV_YUV420_16X2;
	ST_EQ(f_run(), 0);
	ST_EQ(f_diff(w_tiled), 0);
	f_fill(f_src(), F_SW, F_SH, f_y);
	wmb();
	f_job(f_cx, f_cy);
	f_cfg.out[0].fmt = VPE_DRV_YUV420_HEVC;
	ST_EQ(f_run(), 0);
	t16x2(f_dst(), mem + F_REFW_OFF, F_W, F_W, false);
	memcpy(f_dst(), mem + F_REFW_OFF, F_W * F_W * 3 / 2);
	ST_EQ(f_diff(w_id), 0);

	/*
	 * TMNR: a flat 110 against a reference of 100 above and 200 below:
	 * the top moves toward it (motion k1 20 / k2 30), more with a
	 * stronger 3D strength; the bottom (moved by 90) stays; the
	 * filtered picture goes to the reference-write buffer.
	 */
	memset(f_src(), 110, F_SW * F_SH);
	memset(ref, 100, F_SW * F_SH / 2);
	memset(ref + F_SW * F_SH / 2, 200, F_SW * F_SH / 2);
	memset(ref + F_SW * F_SH, 0x80, F_SW * F_SH / 2);
	memset(refw, 0, F_W * F_W * 3 / 2);
	wmb();
	for (i = 8; i <= 64; i *= 2) {
		f_job(0, 0);
		f_cfg.tmnr.en = 1;
		f_cfg.tmnr.luma_en = 1;
		f_cfg.tmnr.refr_addr = phys_base + F_REF_OFF;
		f_cfg.tmnr.refw_en = 1;
		f_cfg.tmnr.refw_addr = phys_base + F_REFW_OFF;
		f_cfg.tmnr.mtn_addr = phys_base + MTN_OFF;
		f_cfg.tmnr.mtn_size = 0x10000;
		f_cfg.tmnr.mtn_th_y[0] = 20;
		f_cfg.tmnr.mtn_th_y[1] = 30;
		f_cfg.tmnr.nr_str_y_3d = i;
		ST_EQ(f_run(), 0);
		ST_CHECK(d[0] < 110 && d[0] > 100 && (last < 0 || d[0] < last));
		ST_EQ(d[(F_W - 1) * F_W], 110);
		last = d[0];
	}
	rmb();
	ST_EQ(memcmp(refw, d, F_W * F_W), 0);
	/*
	 * the motion buffer the model writes (a bit per 8x8 block, 32 bytes
	 * per band of 8 rows): the bottom 16 rows moved (90 > k1), the top not
	 */
	ST_EQ(mem[MTN_OFF], 0);
	ST_EQ(mem[MTN_OFF + 6 * 32], 0xff);
	ST_EQ(mem[MTN_OFF + 7 * 32], 0xff);

	/* sharpening: across a 60 / 160 edge the step grows with the strength */
	for (y = 0; y < F_SH; y++)
		for (x = 0; x < F_SW; x++)
			f_src()[y * F_SW + x] = x < 32 ? 60 : 160;
	wmb();
	last = 100;
	for (i = 4; i <= 32; i *= 2) {
		f_job(0, 0);
		f_cfg.shp.en = 1;
		f_cfg.shp.edge_weight_th = 2;
		f_cfg.shp.edge_weight_gain = 175;
		f_cfg.shp.edge_sharp_str1 = i;
		f_cfg.shp.edge_sharp_str2 = i;
		f_cfg.shp.flat_sharp_str = i;
		f_cfg.shp.bright_halo_clip = 255;
		f_cfg.shp.dark_halo_clip = 255;
		ST_EQ(f_run(), 0);
		ST_CHECK(d[8 * F_W + 32] - d[8 * F_W + 31] > last);
		last = d[8 * F_W + 32] - d[8 * F_W + 31];
		ST_CHECK(d[8 * F_W + 4] == 60 && d[8 * F_W + 60] == 160);
	}

	/* MRNR: +-4 noise around 100 smoothed, a 100 / 200 edge kept */
	for (y = 0; y < F_SH; y++)
		for (x = 0; x < F_SW; x++)
			f_src()[y * F_SW + x] = (x < 32 ? 100 : 200) + ((x + y) & 1 ? 4 : -4);
	wmb();
	f_job(0, 0);
	f_cfg.mrnr.en = 1;
	f_cfg.mrnr.nr_strength_y[0] = 15;
	memset(f_cfg.mrnr.t_y_edge_smoothing[0], 64, 8);
	ST_EQ(f_run(), 0);
	ok = 1;
	for (x = 2; x < 30; x++)
		ok &= d[8 * F_W + x] >= 98 && d[8 * F_W + x] <= 102;
	ST_CHECK(ok);
	ST_CHECK(d[8 * F_W + 31] < 110 && d[8 * F_W + 32] > 190);

	/* range conversion of the output: full to limited */
	for (i = 0; i < F_SW * F_SH; i++)
		f_src()[i] = i & 1 ? 255 : 0;
	wmb();
	f_job(0, 0);
	f_cfg.out[0].drt = VPE_DRV_DRT_PC2TV;
	ST_EQ(f_run(), 0);
	ST_EQ(d[0], 16);
	ST_EQ(d[1], 235);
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
	test_features();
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
