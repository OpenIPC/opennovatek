// SPDX-License-Identifier: GPL-2.0
/*
 * osg_selftest.ko: on-target test of open_kdrv_osg and open_kflow_osg in
 * qemu-bench's nt98331, whose nvt-osg engine runs every job of a list (or
 * a single fire), draws masks on raster targets and raises the done
 * interrupt. Load after open_kdrv_osg, open_kflow_osg, open_em and
 * open_usr_proc. Checks:
 *
 *  - kdrv_osg_get(HW_INFO): one chip, one engine;
 *  - osg_drv_ctl_put_job(): a mask, a mosaic and a graphic job on one
 *    head complete with their status DONE, through the interrupt; the
 *    engine's registers then hold the last job's values and the mask is
 *    in the picture; a rotated graphic; masks drawn as programmed (solid,
 *    half transparent, hollow; pixels of a 4:2:0 picture); a job the
 *    engine cannot take fails alone; bad heads are refused without a
 *    callback;
 *  - the kdrv_osg_* handle interface: nodes, trigger, done callback;
 *  - graphics and mosaics drawn (qemu-bench's nvt-osg, see its work=osg):
 *    ARGB1555 with its alpha steps and the colour key, a 4-bit palette
 *    picture, ARGB8888's own alpha, RGB to YCbCr through the driver's
 *    BT.601 weights (CST0..2), a mosaic's 8x8 block averages;
 *  - macroblock-scan targets (qemu-bench's nvt-osg: YUV420 MB, luma in
 *    16x16 tiles, CbCr in 16x8): a mask across tiles, a graphic turned 90
 *    and 270 degrees through the rotation pass and its work buffer;
 *  - kflow_osg through em: windows set with osg_module_set(), jobs from
 *    usr_trigger_osg() (synchronous and with a callback) draw them (the
 *    graphic window's pixels, the mask under the mosaic's average); a
 *    channel without windows finishes at once; a too small picture fails.
 *
 * With single=1 (load open_kdrv_osg with fire_mode=0 first) it runs only
 * the mask pixel checks, by single fire.
 *
 * Uses the HDAL test memory from pa (0x09600000 by default; physical, not kernel RAM):
 * targets and graphic addresses; the mask checks read the pictures back.
 * insmod fails (-EINVAL) if a check does not hold.
 */
#include <linux/completion.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <kdrv_videoosg/osg_drv_ctl.h>
#include <kflow_videoosg/osg_ioctl.h>
#include <kflow_common/em.h>
#include <kflow_common/usr.h>

#ifndef OSG_REGS		/* NA51068 includes this file with its own */
#define OSG_REGS	0xf0300000
#endif
static ulong pa = 0x09600000;
module_param(pa, ulong, 0444);
MODULE_PARM_DESC(pa, "physical base of the 7 MiB of test memory (HDAL, not kernel RAM)");
#define TGT_PA		((u32)pa)
#define GRAPH_PA	((u32)pa + 0x100000)
#define TGT_W		1920
#define TGT_H		1080

/* the graphics' colours through the driver's BT.601 weights (CST0..2, / 128) */
#define RED_Y	76
#define RED_CB	84
#define RED_CR	255
#define GRN_Y	149
#define GRN_CB	42
#define GRN_CR	18
#define WHT_Y	255

/*
 * 4:2:0 targets hold their chroma pairs Cr first: HDAL's YUV420 is NV21 on
 * NA51103 and NA51068 (the NT9832x SDK's vendor_common.h), and the OSG
 * draws the Cb / Cr it is given into them so
 */
#define UV_EVEN(cb, cr)	(cr)
#define UV_ODD(cb, cr)	(cb)

static int failures, checks;

#define ST_CHECK(cond) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		pr_err("osg_selftest: line %d: %s FAILED\n", __LINE__, #cond); \
	} \
} while (0)
#define ST_EQ(a, b) do { \
	long long _a = (long long)(a), _b = (long long)(b); \
	checks++; \
	if (_a != _b) { \
		failures++; \
		pr_err("osg_selftest: line %d: %s = %lld (%#llx), expected %lld (%#llx)\n", \
		       __LINE__, #a, _a, _a, _b, _b); \
	} \
} while (0)

static void __iomem *regs;
static int single;
module_param(single, int, 0444);
MODULE_PARM_DESC(single, "1: open_kdrv_osg runs fire_mode=0");

static u32 reg(u32 off)
{
	return readl(regs + off);
}

/* one byte of physical memory (the HDAL test area, not kernel RAM) */
static int pix(phys_addr_t pa)
{
	void __iomem *m = ioremap(pa & PAGE_MASK, PAGE_SIZE);
	int v;

	if (!m)
		return -1;
	v = readb(m + (pa & ~PAGE_MASK));
	iounmap(m);
	return v;
}

/* ---- direct engine jobs ---- */

struct st_head {
	struct osg_drv_job_head head;
	struct osg_drv_job_cfg cfg[4];
	struct completion done;
	int calls;
};

static void st_head_done(struct osg_drv_job_head *h)
{
	struct st_head *s = container_of(h, struct st_head, head);

	s->calls++;
	complete(&s->done);
}

static void st_target(struct osg_drv_job_cfg *c)
{
	c->dst_img.addr = TGT_PA;
	c->dst_img.w = TGT_W;
	c->dst_img.h = TGT_H;
	c->dst_img.fmt = OSG_DST_YUV420_SEM_P;
}

static void st_head_init(struct st_head *s, int n)
{
	int i;

	memset(s, 0, sizeof(*s));
	init_completion(&s->done);
	INIT_LIST_HEAD(&s->head.job_list_root);
	for (i = 0; i < n; i++)
		list_add_tail(&s->cfg[i].list, &s->head.job_list_root);
	s->head.num = n;
	s->head.id = 0x5100 + n;
	s->head.callback = st_head_done;
}

static void test_put_job(void)
{
	struct osg_drv_hw_info hw = { 0 };
	struct st_head *s = kzalloc(sizeof(*s), GFP_KERNEL);
	struct osg_drv_job_cfg *c;
	int i;

	if (!s) {
		ST_CHECK(0);
		return;
	}
	ST_EQ(kdrv_osg_get(0, OSG_KDRV_PARAM_HW_INFO, &hw), 0);
	ST_EQ(hw.chip_num, 1);
	ST_EQ(hw.eng_num, 1);

	st_head_init(s, 3);
	c = &s->cfg[0];
	st_target(c);
	c->op = OSG_DRV_MASK;
	c->mask.disp_x = 100;
	c->mask.disp_y = 50;
	c->mask.img_w = 200;
	c->mask.img_h = 100;
	c->mask.y0 = 0x10;
	c->mask.y1 = 0x11;
	c->mask.cb = 0x80;
	c->mask.cr = 0x81;
	c->mask.fg_alpha = 7;
	c = &s->cfg[1];
	st_target(c);
	c->op = OSG_DRV_MOSAIC;
	c->mosaic.disp_x = 300;
	c->mosaic.disp_y = 200;
	c->mosaic.img_w = 3 * 512;	/* one strip with 8x8 blocks */
	c->mosaic.img_h = 64;
	c->mosaic.fg_alpha = 7;
	c = &s->cfg[2];
	st_target(c);
	c->op = OSG_DRV_GRAPH;
	c->graph.img_addr = GRAPH_PA;
	c->graph.img_w = 48;
	c->graph.img_h = 32;
	c->graph.disp_x = 1000;
	c->graph.disp_y = 600;
	c->graph.src_fmt = OSG_SRC_ARGB1555;
	c->graph.fg_alpha = 7;
	ST_EQ(osg_drv_ctl_put_job(&s->head), OSG_DRV_STS_OK);
	ST_CHECK(wait_for_completion_timeout(&s->done, 3 * HZ));
	ST_EQ(s->calls, 1);
	for (i = 0; i < 3; i++)
		ST_EQ(s->cfg[i].sts, OSG_DRV_STS_DONE);
	/* the engine ran the whole list: its registers hold the last job (the graphic) */
	ST_EQ(reg(0x000), 0x00050003u | (1u << 13));
	ST_EQ(reg(0x010), TGT_PA);
	ST_EQ(reg(0x00c), TGT_H);
	ST_EQ(reg(0x014), TGT_W);
	ST_EQ(reg(0x018), GRAPH_PA);
	ST_EQ(reg(0x01c), 48 | (32u << 16));
	ST_EQ(reg(0x020), 1000 | (600u << 16));
	ST_EQ(reg(0x028), 0x11811080u);		/* the mask's colour, not rewritten */
	ST_EQ(reg(0x024), 7u << 4);
	/* the opaque mask is in the picture: Y0 on even columns, Y1 on odd ones */
	ST_EQ(pix(TGT_PA + 50 * TGT_W + 100), 0x10);
	ST_EQ(pix(TGT_PA + 50 * TGT_W + 101), 0x11);
	ST_EQ(pix(TGT_PA + 149 * TGT_W + 299), 0x11);
	ST_EQ(pix(TGT_PA + TGT_W * TGT_H + 25 * TGT_W + 100), UV_EVEN(0x80, 0x81));
	ST_EQ(pix(TGT_PA + TGT_W * TGT_H + 25 * TGT_W + 101), UV_ODD(0x80, 0x81));
	ST_EQ(reg(0x030), 0);		/* fire bits cleared by the engine */
	ST_EQ(reg(0x070), 0);		/* status written back */
	pr_info("osg_selftest: put_job: 3 jobs done, engine registers as programmed\n");

	/* a rotated graphic on a macroblock target: rotation buffer, two fires */
	st_head_init(s, 1);
	c = &s->cfg[0];
	st_target(c);
	c->dst_img.fmt = OSG_DST_YUV420_MB;
	c->dst_img.h = 1088;
	c->op = OSG_DRV_GRAPH;
	c->graph.img_addr = GRAPH_PA;
	c->graph.img_w = 48;
	c->graph.img_h = 32;
	c->graph.disp_x = 64;
	c->graph.disp_y = 32;
	c->graph.src_fmt = OSG_SRC_ARGB8888;
	c->graph.rot_mode = OSG_DRV_ROT_90;
	c->graph.rot_addr = GRAPH_PA + 0x100000;
	c->graph.rot_size = osg_drv_uti_cal_rot_buf_size(OSG_SRC_ARGB8888, 48, 32);
	c->graph.fg_alpha = 7;
	ST_EQ(osg_drv_ctl_put_job(&s->head), OSG_DRV_STS_OK);
	ST_CHECK(wait_for_completion_timeout(&s->done, 3 * HZ));
	ST_EQ(s->cfg[0].sts, OSG_DRV_STS_DONE);
	ST_EQ(reg(0x050), GRAPH_PA + 0x100000);
	ST_EQ(reg(0x000) >> 14 & 3, 3);		/* MB, 90 degrees */
	ST_EQ(reg(0x000) >> 26 & 7, OSG_SRC_ARGB8888);

	/* one job outside the picture: it alone fails */
	st_head_init(s, 2);
	st_target(&s->cfg[0]);
	s->cfg[0].op = OSG_DRV_MASK;
	s->cfg[0].mask.disp_x = 1900;
	s->cfg[0].mask.img_w = 40;
	s->cfg[0].mask.img_h = 40;
	st_target(&s->cfg[1]);
	s->cfg[1].op = OSG_DRV_MASK;
	s->cfg[1].mask.img_w = 40;
	s->cfg[1].mask.img_h = 40;
	ST_EQ(osg_drv_ctl_put_job(&s->head), OSG_DRV_STS_OK);
	ST_CHECK(wait_for_completion_timeout(&s->done, 3 * HZ));
	ST_EQ(s->cfg[0].sts, OSG_DRV_STS_ERROR);
	ST_EQ(s->cfg[1].sts, OSG_DRV_STS_DONE);
	ST_EQ(s->calls, 1);

	/* every job bad: the head still completes, no engine run */
	st_head_init(s, 1);
	st_target(&s->cfg[0]);
	s->cfg[0].op = 7;
	ST_EQ(osg_drv_ctl_put_job(&s->head), OSG_DRV_STS_OK);
	ST_CHECK(wait_for_completion_timeout(&s->done, 3 * HZ));
	ST_EQ(s->cfg[0].sts, OSG_DRV_STS_ERROR);

	/* refused heads: no callback */
	ST_EQ(osg_drv_ctl_put_job(NULL), OSG_DRV_STS_ERROR);
	st_head_init(s, 2);
	s->head.num = 3;
	ST_EQ(osg_drv_ctl_put_job(&s->head), OSG_DRV_STS_ERROR);
	s->head.num = 2;
	s->head.eng = 1;
	ST_EQ(osg_drv_ctl_put_job(&s->head), OSG_DRV_STS_ERROR);
	s->head.eng = 0;
	s->head.callback = NULL;
	ST_EQ(osg_drv_ctl_put_job(&s->head), OSG_DRV_STS_ERROR);
	ST_EQ(s->calls, 0);

	ST_EQ(osg_drv_uti_cal_rot_buf_size(OSG_SRC_ARGB8888, 32, 32), 4 * 1024);
	kfree(s);
}

/* ---- handle interface ---- */

static DECLARE_COMPLETION(st_trig_done);
static u32 st_trig_id, st_trig_p0;

static void st_trig_cb(UINT32 id, UINT32 p0, UINT32 p1)
{
	st_trig_id = id;
	st_trig_p0 = p0;
	complete(&st_trig_done);
}

static void test_handles(void)
{
	struct osg_drv_dst_img dst = { .addr = TGT_PA, .w = TGT_W, .h = TGT_H,
				       .fmt = OSG_DST_YUV420_SEM_P };
	struct osg_drv_mask_cfg m = { 0 };
	struct osg_drv_trig_sts ts;
	INT32 h, id;

	ST_EQ(kdrv_osg_open(0, 1), -1);
	h = kdrv_osg_open(0, 0);
	ST_EQ(h, 0);
	ST_EQ(kdrv_osg_set(h, OSG_KDRV_PARAM_GEN_NODE, NULL), -1);	/* no cfg yet */
	ST_EQ(kdrv_osg_set(h, OSG_KDRV_PARAM_DST_IMG, &dst), 0);
	m.disp_x = 8;
	m.disp_y = 8;
	m.img_w = 64;
	m.img_h = 32;
	m.fg_alpha = 4;
	ST_EQ(kdrv_osg_set(h, OSG_KDRV_PARAM_MASK_CFG, &m), 0);
	ST_EQ(kdrv_osg_set(h, OSG_KDRV_PARAM_GEN_NODE, NULL), 0);
	m.disp_x = 200;
	ST_EQ(kdrv_osg_set(h, OSG_KDRV_PARAM_MASK_CFG, &m), 0);
	ST_EQ(kdrv_osg_set(h, OSG_KDRV_PARAM_GEN_NODE, NULL), 0);
	ST_EQ(kdrv_osg_set(h, OSG_KDRV_PARAM_DONE_CB, (void *)st_trig_cb), 0);
	id = kdrv_osg_trigger(h, NULL);
	ST_CHECK(id > 0);
	ST_CHECK(wait_for_completion_timeout(&st_trig_done, 3 * HZ));
	ST_EQ(st_trig_id, id);
	ST_EQ(st_trig_p0, 0);
	ST_EQ(kdrv_osg_get(h, OSG_KDRV_PARAM_TRIG_STS, &ts), 0);
	ST_EQ(ts.ser_num, id);
	ST_EQ(ts.sts, 0);
	ST_EQ(kdrv_osg_trigger(h, NULL), -1);	/* nothing collected */
	ST_EQ(kdrv_osg_close(h), 0);
	ST_EQ(kdrv_osg_set(h, OSG_KDRV_PARAM_DST_IMG, &dst), -1);	/* closed */
}

/* ---- kflow_osg through em ---- */

static DECLARE_COMPLETION(st_usr_done);
static int st_usr_status = -100;

static int st_usr_cb(void *cb_info, void *user_data)
{
	usr_osg_cb_info *ci = cb_info;

	st_usr_status = ci->status;
	complete(&st_usr_done);
	return 0;
}

static void test_flow(void)
{
	struct osg_mask_mosaic_win_t mw[2];
	struct osg_window_info_t gw[1];
	struct multi_osg_mask_mosaic_win_info_t mi;
	struct multi_osg_window_info_t gi;
	struct osg_mask_palette_table_t *mp = kzalloc(sizeof(*mp), GFP_KERNEL);
	usr_buffer_info_t buf = { .ddr_id = 0, .addr_pa = TGT_PA, .size = TGT_W * TGT_H * 3 / 2 };
	usr_video_frame_info_t info = { 0 };
	usr_osg_param_t prm = { 0 };
	usr_callback_func_t cb = { .callback = st_usr_cb };
	unsigned int fd, fd2;

	if (!mp) {
		ST_CHECK(0);
		return;
	}
	fd = usr_alloc_fd(USR_ENTITY_TYPE_OSG, 0, 0, 1);
	fd2 = usr_alloc_fd(USR_ENTITY_TYPE_OSG, 0, 0, 2);
	ST_EQ(fd, EM_FD(TYPE_OSG, 0, 0, 1));
	ST_EQ(fd2, EM_FD(TYPE_OSG, 0, 0, 2));

	mp->tbl[2] = (osg_color_ycbcr_t){ 0x20, 0x21, 0x90, 0x91 };
	ST_EQ(osg_module_set(IOCTL_OSG_SET_MASK_PALETTE_TABLE, (unsigned long)mp), 0);
	memset(mw, 0, sizeof(mw));
	mw[0].enable = 1;
	mw[0].mask_idx = 1;
	mw[0].st_pos[0] = (struct osg_mask_mosaic_win_pos_t){ 64, 32 };
	mw[0].st_pos[2] = (struct osg_mask_mosaic_win_pos_t){ 128, 64 };
	mw[0].align_type = OSG_ALIGN_BOTTOM_RIGHT;
	mw[0].alpha = 255;
	mw[0].pal_sel = 2;
	mw[1] = mw[0];
	mw[1].mask_idx = 3;
	mw[1].mosaic_en = 1;
	mw[1].mosaic_blk_sz = (struct osg_mosaic_blk_size_t){ 16, 16 };
	mi = (struct multi_osg_mask_mosaic_win_info_t){ fd, 2, mw };
	ST_EQ(osg_module_set(IOCTL_OSG_SET_MULTI_MASK, (unsigned long)&mi), 0);
	memset(gw, 0, sizeof(gw));
	gw[0].enable = 1;
	gw[0].osg_idx = 0;
	gw[0].st_grap.type = OSG_SRC_ARGB1555;
	gw[0].st_grap.width = 48;
	gw[0].st_grap.height = 32;
	gw[0].st_grap.pa_addr = GRAPH_PA;
	gw[0].st_disp.pos_x = 32;
	gw[0].st_disp.pos_y = 16;
	gw[0].st_disp.fg_alpha = 7;
	gi = (struct multi_osg_window_info_t){ fd, 1, gw };
	ST_EQ(osg_module_set(IOCTL_OSG_SET_MULTI_WINDOW, (unsigned long)&gi), 0);
	/* its picture: column 0 alpha 0, the rest opaque red; the target grey */
	{
		void __iomem *g = ioremap(GRAPH_PA, 48 * 32 * 2);
		void __iomem *t = ioremap(TGT_PA, 64 * TGT_W);
		void __iomem *c = ioremap(TGT_PA + TGT_W * TGT_H, 32 * TGT_W);
		int i;

		if (g && t && c) {
			for (i = 0; i < 48 * 32; i++)
				writew(i % 48 ? 0xFC00 : 0x7C00, g + i * 2);
			memset_io(t, 0x10, 64 * TGT_W);
			memset_io(c, 0x80, 32 * TGT_W);
		} else {
			ST_CHECK(0);
		}
		if (g)
			iounmap(g);
		if (t)
			iounmap(t);
		if (c)
			iounmap(c);
	}
	gw[0].osg_idx = 9999;		/* refused whole (NA51068: stored, never drawn) */
#ifdef OSG_WIN_CHECK_CONTENT
	ST_EQ(osg_module_set(IOCTL_OSG_SET_MULTI_WINDOW, (unsigned long)&gi), 0);
	gw[0].osg_idx = 0;
	ST_EQ(osg_module_set(IOCTL_OSG_SET_MULTI_WINDOW, (unsigned long)&gi), 0);
#else
	ST_EQ(osg_module_set(IOCTL_OSG_SET_MULTI_WINDOW, (unsigned long)&gi), -1);
#endif
	gw[0].osg_idx = 0;
	memset(gw, 0, sizeof(gw));
	ST_EQ(osg_module_get(IOCTL_OSG_GET_MULTI_WINDOW, (unsigned long)&gi), 0);
	ST_EQ(gw[0].st_grap.pa_addr, GRAPH_PA);	/* the stored set, not the refused one */

	info.type = VPD_BUFTYPE_YUV420_SP;
	info.dim.w = TGT_W;
	info.dim.h = TGT_H;
	ST_EQ(usr_trigger_osg(fd, &buf, &info, &prm, NULL, NULL), 0);
	/* last engine job: the graphic (masks and mosaics go first) */
	ST_EQ(reg(0x020), 32 | (16u << 16));
	ST_EQ(reg(0x01c), 48 | (32u << 16));
	ST_EQ(reg(0x018), GRAPH_PA);
	ST_EQ(reg(0x000) >> 7 & 3, OSG_DRV_GRAPH);
	ST_EQ(reg(0x028), 0x21912090u);	/* the mask's cb y0 cr y1 */
	/*
	 * the mask, bottom-right aligned, from mask palette entry 2 (Y0 0x20,
	 * Y1 0x21), and the mosaic window on the same place: NA51103 draws
	 * from the lowest index up, the mosaic (3) over the mask (1), each
	 * block the average; NA51068 from the highest down, the mask on top
	 */
#ifdef CHIP_NA51068
	ST_EQ(pix(TGT_PA + (TGT_H - 64) * TGT_W + TGT_W - 128), 0x20);
#else
	ST_EQ(pix(TGT_PA + (TGT_H - 64) * TGT_W + TGT_W - 128), 0x21);
#endif
	ST_EQ(pix(TGT_PA + (TGT_H - 33) * TGT_W + TGT_W - 65), 0x21);
	ST_EQ(pix(TGT_PA + TGT_W * TGT_H + (TGT_H - 64) / 2 * TGT_W + TGT_W - 128),
	      UV_EVEN(0x90, 0x91));
	/* the graphic window at (32, 16): its first column A 0, the rest opaque red */
	ST_EQ(pix(TGT_PA + 16 * TGT_W + 32), 0x10);
	ST_EQ(pix(TGT_PA + 16 * TGT_W + 33), RED_Y);
	ST_EQ(pix(TGT_PA + 47 * TGT_W + 79), RED_Y);
	ST_EQ(pix(TGT_PA + 48 * TGT_W + 40), 0x10);
	ST_EQ(pix(TGT_PA + TGT_W * TGT_H + 8 * TGT_W + 34), UV_EVEN(RED_CB, RED_CR));
	ST_EQ(pix(TGT_PA + TGT_W * TGT_H + 8 * TGT_W + 35), UV_ODD(RED_CB, RED_CR));

	/* nothing set on fd2: done at once */
	ST_EQ(usr_trigger_osg(fd2, &buf, &info, &prm, NULL, NULL), 0);
	/* a picture larger than its buffer */
	buf.size = 1000;
	ST_EQ(usr_trigger_osg(fd, &buf, &info, &prm, NULL, NULL), -2);
	buf.size = TGT_W * TGT_H * 3 / 2;
	/* with a callback */
	ST_EQ(usr_trigger_osg(fd, &buf, &info, &prm, &cb, NULL), 0);
	ST_CHECK(wait_for_completion_timeout(&st_usr_done, 3 * HZ));
	ST_EQ(st_usr_status, JOB_STATUS_FINISH);

	usr_free_fd(fd);
	usr_free_fd(fd2);
	kfree(mp);
}

/*
 * Graphics and a mosaic on a small 4:2:0 picture (64 x 32 at GR_PA, Y =
 * 0x10, CbCr 0x80, a ramp where the mosaic goes), in one list.
 */
#define GR_PA	((u32)pa + 0x500000)
#define GR_IMG	((u32)pa + 0x510000)
#define GR_W	64
#define GR_H	32

static int gr_y(u32 x, u32 y)
{
	return pix(GR_PA + y * GR_W + x);
}

static int gr_uv(u32 x, u32 y)
{
	return pix(GR_PA + GR_W * GR_H + (y / 2) * GR_W + x);
}

static void gr_job(struct osg_drv_job_cfg *c, u32 op)
{
	c->dst_img.addr = GR_PA;
	c->dst_img.w = GR_W;
	c->dst_img.h = GR_H;
	c->dst_img.fmt = OSG_DST_YUV420_SEM_P;
	c->op = op;
}

static void test_graph_pixels(void)
{
	static const u16 g1555[8] = { 0x7C00, 0x7C00, 0xFC00, 0xFC00,	/* red, A 0 / 1 */
				      0x83E0, 0x83E0, 0x801F, 0x801F };	/* green, blue */
	static const u32 g8888[4] = { 0x80FF0000, 0xFFFF0000, 0x00FF0000, 0xFF00FF00 };
	static const u8 g4[4] = { 0x10, 0x02, 0x21, 0x00 };	/* low nibble first */
	struct st_head *s = kzalloc(sizeof(*s), GFP_KERNEL);
	void __iomem *m = ioremap(GR_PA, PAGE_SIZE);
	void __iomem *g = ioremap(GR_IMG, PAGE_SIZE);
	struct osg_drv_job_cfg *c;
	u32 x, y, sum, n, ay[2], acb, acr;
	int i;

	if (!s || !m || !g) {
		ST_CHECK(0);
		goto out;
	}
	memset_io(m, 0x10, GR_W * GR_H);
	memset_io(m + GR_W * GR_H, 0x80, GR_W * GR_H / 2);
	/* the mosaic's area (32..47, 16..23): Y ramps, Cb / Cr per column */
	for (y = 16; y < 24; y++)
		for (x = 32; x < 48; x++)
			writeb(x * 3 + y * 5, m + y * GR_W + x);
	for (y = 8; y < 12; y++)
		for (x = 32; x < 48; x++)
			writeb(x & 1 ? 255 - x * 4 : x * 2 + y, m + GR_W * GR_H + y * GR_W + x);
	/* expected: each 8x8 block's rounded Y average, the CbCr over its pairs */
	for (i = 0; i < 2; i++) {
		for (sum = 0, n = 0, y = 16; y < 24; y++)
			for (x = 32 + 8 * i; x < 40 + 8 * i; x++, n++)
				sum += (x * 3 + y * 5) & 0xFF;
		ay[i] = (sum + n / 2) / n;
	}
	for (acb = 0, acr = 0, n = 0, y = 8; y < 12; y++)
		for (x = 32; x < 40; x += 2, n++) {
			acb += x * 2 + y;
			acr += 255 - (x + 1) * 4;
		}
	acb = (acb + n / 2) / n;
	acr = (acr + n / 2) / n;
	for (i = 0; i < 16; i++)
		writew(g1555[i % 8], g + i * 2);
	for (i = 0; i < 8; i++)
		writel(g8888[i % 4], g + 0x100 + i * 4);
	for (i = 0; i < 8; i++)
		writeb(g4[i % 4], g + 0x200 + i);

	st_head_init(s, 4);
	c = &s->cfg[0];			/* ARGB1555 8x2 at (8, 4), blue keyed out */
	gr_job(c, OSG_DRV_GRAPH);
	c->graph.img_addr = GR_IMG;
	c->graph.img_w = 8;
	c->graph.img_h = 2;
	c->graph.disp_x = 8;
	c->graph.disp_y = 4;
	c->graph.src_fmt = OSG_SRC_ARGB1555;
	c->graph.fg_alpha = 7;
	c->graph.bg_alpha = 0;
	c->graph.color_key_en = 1;
	c->graph.color_key = (struct osg_palette_info){ .b = 0xff };
	c = &s->cfg[1];			/* ARGB8888 4x2 at (16, 12): its own alpha */
	gr_job(c, OSG_DRV_GRAPH);
	c->graph.img_addr = GR_IMG + 0x100;
	c->graph.img_w = 4;
	c->graph.img_h = 2;
	c->graph.disp_x = 16;
	c->graph.disp_y = 12;
	c->graph.src_fmt = OSG_SRC_ARGB8888;
	c->graph.fg_alpha = 7;
	c = &s->cfg[2];			/* 4-bit palette 8x2 at (8, 20) */
	gr_job(c, OSG_DRV_GRAPH);
	c->graph.img_addr = GR_IMG + 0x200;
	c->graph.img_w = 8;
	c->graph.img_h = 2;
	c->graph.disp_x = 8;
	c->graph.disp_y = 20;
	c->graph.src_fmt = OSG_SRC_4BIT_PALETTE;
	c->graph.fg_alpha = 7;
	c->graph.pal_tab[1] = (struct osg_palette_info){ 0xff, 0xff, 0xff, 0xff };
	c->graph.pal_tab[2] = (struct osg_palette_info){ 0, 0, 0xff, 0xff };
	c = &s->cfg[3];			/* mosaic 16x8, 8x8 blocks, at (32, 16) */
	gr_job(c, OSG_DRV_MOSAIC);
	c->mosaic.disp_x = 32;
	c->mosaic.disp_y = 16;
	c->mosaic.img_w = 16;
	c->mosaic.img_h = 8;
	c->mosaic.block_size = OSG_MOSAIC_BLK_8X8;
	c->mosaic.fg_alpha = 7;
	ST_EQ(osg_drv_ctl_put_job(&s->head), OSG_DRV_STS_OK);
	ST_CHECK(wait_for_completion_timeout(&s->done, 3 * HZ));
	for (i = 0; i < 4; i++)
		ST_EQ(s->cfg[i].sts, OSG_DRV_STS_DONE);
	/* ARGB1555: A 0 at background step 0, red / green opaque, blue keyed */
	ST_EQ(gr_y(8, 4), 0x10);
	ST_EQ(gr_y(10, 4), RED_Y);
	ST_EQ(gr_y(13, 5), GRN_Y);
	ST_EQ(gr_y(14, 4), 0x10);
	ST_EQ(gr_uv(10, 4), UV_EVEN(RED_CB, RED_CR));
	ST_EQ(gr_uv(11, 4), UV_ODD(RED_CB, RED_CR));
	ST_EQ(gr_uv(12, 4), UV_EVEN(GRN_CB, GRN_CR));
	ST_EQ(gr_uv(13, 4), UV_ODD(GRN_CB, GRN_CR));
	ST_EQ(gr_uv(8, 4), 0x80);
	ST_EQ(gr_uv(14, 4), 0x80);
	/* ARGB8888: alpha 0x80 (129/256 over 0x10), 0xff, 0 */
	ST_EQ(gr_y(16, 12), (RED_Y * 129 + 0x10 * 127) >> 8);
	ST_EQ(gr_y(17, 13), RED_Y);
	ST_EQ(gr_y(18, 12), 0x10);
	ST_EQ(gr_y(19, 12), GRN_Y);
	/* the palette picture: 0 transparent, 1 white, 2 red */
	ST_EQ(gr_y(8, 20), 0x10);
	ST_EQ(gr_y(9, 20), WHT_Y);
	ST_EQ(gr_y(10, 21), RED_Y);
	ST_EQ(gr_y(11, 20), 0x10);
	ST_EQ(gr_y(12, 20), WHT_Y);
	ST_EQ(gr_y(15, 21), 0x10);
	/* the mosaic: each block its average; nothing past the window */
	ST_EQ(gr_y(32, 16), ay[0]);
	ST_EQ(gr_y(39, 23), ay[0]);
	ST_EQ(gr_y(40, 16), ay[1]);
	ST_EQ(gr_y(47, 20), ay[1]);
	ST_EQ(gr_y(48, 16), 0x10);
	ST_EQ(gr_y(32, 24), 0x10);
	ST_EQ(gr_uv(32, 16), acb);
	ST_EQ(gr_uv(37, 22), acr);
	pr_info("osg_selftest: graphics and mosaics drawn as programmed\n");
out:
	if (m)
		iounmap(m);
	if (g)
		iounmap(g);
	kfree(s);
}

/*
 * Masks on a small 4:2:0 picture (64 x 32 at SM_PA, Y = 0x10, UV = 0x80):
 * opaque, half transparent and hollow (2-pixel border), in one list (or
 * as three single fires).
 */
#define SM_PA	((u32)pa + 0x400000)
#define SM_W	64
#define SM_H	32

static int sm_y(u32 x, u32 y)
{
	return pix(SM_PA + y * SM_W + x);
}

static int sm_uv(u32 x, u32 y)
{
	return pix(SM_PA + SM_W * SM_H + (y / 2) * SM_W + x);
}

static void sm_mask(struct osg_drv_job_cfg *c, u32 x, u32 y, u32 w, u32 h, u32 alpha,
		    u32 hollow)
{
	c->dst_img.addr = SM_PA;
	c->dst_img.w = SM_W;
	c->dst_img.h = SM_H;
	c->dst_img.fmt = OSG_DST_YUV420_SEM_P;
	c->op = OSG_DRV_MASK;
	c->mask.disp_x = x;
	c->mask.disp_y = y;
	c->mask.img_w = w;
	c->mask.img_h = h;
	c->mask.y0 = 0xf0;
	c->mask.y1 = 0xf0;
	c->mask.cb = 0x20;
	c->mask.cr = 0xe0;
	c->mask.fg_alpha = alpha;
	c->mask.hollow_en = hollow;
	c->mask.hollow_bd_size = OSG_HOLLOW_BD_2PIX;
}

static void test_mask_pixels(void)
{
	struct st_head *s = kzalloc(sizeof(*s), GFP_KERNEL);
	void __iomem *m = ioremap(SM_PA, PAGE_SIZE);
	int i;

	if (!s || !m) {
		ST_CHECK(0);
		goto out;
	}
	memset_io(m, 0x10, SM_W * SM_H);
	memset_io(m + SM_W * SM_H, 0x80, SM_W * SM_H / 2);
	st_head_init(s, 3);
	sm_mask(&s->cfg[0], 8, 4, 16, 8, 7, 0);		/* opaque */
	sm_mask(&s->cfg[1], 32, 4, 16, 8, 4, 0);	/* 4/8 */
	sm_mask(&s->cfg[2], 8, 16, 24, 12, 7, 1);	/* hollow */
	ST_EQ(osg_drv_ctl_put_job(&s->head), OSG_DRV_STS_OK);
	ST_CHECK(wait_for_completion_timeout(&s->done, 3 * HZ));
	for (i = 0; i < 3; i++)
		ST_EQ(s->cfg[i].sts, OSG_DRV_STS_DONE);
	/* opaque */
	ST_EQ(sm_y(8, 4), 0xf0);
	ST_EQ(sm_y(23, 11), 0xf0);
	ST_EQ(sm_y(7, 4), 0x10);
	ST_EQ(sm_y(24, 4), 0x10);
	ST_EQ(sm_y(8, 12), 0x10);
	ST_EQ(sm_uv(8, 4), UV_EVEN(0x20, 0xe0));
	ST_EQ(sm_uv(9, 4), UV_ODD(0x20, 0xe0));
	ST_EQ(sm_uv(6, 4), 0x80);
	/* half: (0xf0 + 0x10) / 2 */
	ST_EQ(sm_y(32, 4), 0x80);
	ST_EQ(sm_uv(32, 4), (UV_EVEN(0x20, 0xe0) + 0x80) / 2);
	ST_EQ(sm_y(31, 4), 0x10);
	/* hollow, 2-pixel border */
	ST_EQ(sm_y(8, 16), 0xf0);
	ST_EQ(sm_y(9, 22), 0xf0);
	ST_EQ(sm_y(10, 22), 0x10);
	ST_EQ(sm_y(20, 22), 0x10);
	ST_EQ(sm_y(30, 22), 0xf0);
	ST_EQ(sm_y(20, 26), 0xf0);
	ST_EQ(sm_y(20, 27), 0xf0);
	ST_EQ(sm_y(20, 28), 0x10);
	/* the last job's registers */
	ST_EQ(reg(0x020), 8 | (16u << 16));
	ST_EQ(reg(0x01c), 24 | (12u << 16));
	ST_EQ(reg(0x024) >> 16 & 1, 1);
	pr_info("osg_selftest: masks drawn as programmed\n");
out:
	if (m)
		iounmap(m);
	kfree(s);
}

/*
 * A 64 x 32 YUV420 MB target at MB_PA (Y 0x10, UV 0x80): a mask from (8,
 * 4) 16 x 8 (across a tile edge), an ARGB8888 graphic 4 x 2 (R G W R /
 * G W R G) turned 90 degrees at (40, 8) and 270 at (48, 8): 2 wide, 4
 * high. Turned 90 (clockwise) pixel (u, v) is the graphic's (v, 1 - u),
 * 270 (3 - v, u).
 */
#define MB_PA	((u32)pa + 0x600000)
#define MB_IMG	((u32)pa + 0x610000)
#define MB_ROT	((u32)pa + 0x620000)
#define MB_W	64
#define MB_H	32

static int mb_y(u32 x, u32 y)
{
	return pix(MB_PA + (y / 16) * MB_W * 16 + (x / 16) * 256 + (y % 16) * 16 + x % 16);
}

static int mb_uv(u32 x, u32 y)
{
	return pix(MB_PA + MB_W * MB_H + (y / 16) * MB_W * 8 + (x / 16) * 128 +
		   (y / 2 % 8) * 16 + x % 16);
}

static void mb_graph(struct osg_drv_job_cfg *c, u32 rot, u32 x)
{
	c->dst_img.addr = MB_PA;
	c->dst_img.w = MB_W;
	c->dst_img.h = MB_H;
	c->dst_img.fmt = OSG_DST_YUV420_MB;
	c->op = OSG_DRV_GRAPH;
	c->graph.img_addr = MB_IMG;
	c->graph.img_w = 4;
	c->graph.img_h = 2;
	c->graph.disp_x = x;
	c->graph.disp_y = 8;
	c->graph.src_fmt = OSG_SRC_ARGB8888;
	c->graph.rot_mode = rot;
	c->graph.rot_addr = MB_ROT + (x << 6);
	c->graph.rot_size = osg_drv_uti_cal_rot_buf_size(OSG_SRC_ARGB8888, 4, 2);
	c->graph.fg_alpha = 7;
}

static void test_mb_pixels(void)
{
	static const u32 g[8] = { 0xffff0000, 0xff00ff00, 0xffffffff, 0xffff0000,
				  0xff00ff00, 0xffffffff, 0xffff0000, 0xff00ff00 };
	static const u8 gy[8] = { RED_Y, GRN_Y, WHT_Y, RED_Y, GRN_Y, WHT_Y, RED_Y, GRN_Y };
	struct st_head *s = kzalloc(sizeof(*s), GFP_KERNEL);
	void __iomem *m = ioremap(MB_PA, PAGE_SIZE);
	void __iomem *gm = ioremap(MB_IMG, PAGE_SIZE);
	int i, u, v;

	if (!s || !m || !gm) {
		ST_CHECK(0);
		goto out;
	}
	memset_io(m, 0x10, MB_W * MB_H);
	memset_io(m + MB_W * MB_H, 0x80, MB_W * MB_H / 2);
	for (i = 0; i < 8; i++)
		writel(g[i], gm + i * 4);
	st_head_init(s, 3);
	sm_mask(&s->cfg[0], 8, 4, 16, 8, 7, 0);
	s->cfg[0].dst_img.addr = MB_PA;
	s->cfg[0].dst_img.fmt = OSG_DST_YUV420_MB;
	mb_graph(&s->cfg[1], OSG_DRV_ROT_90, 40);
	mb_graph(&s->cfg[2], OSG_DRV_ROT_270, 48);
	ST_EQ(osg_drv_ctl_put_job(&s->head), OSG_DRV_STS_OK);
	ST_CHECK(wait_for_completion_timeout(&s->done, 3 * HZ));
	for (i = 0; i < 3; i++)
		ST_EQ(s->cfg[i].sts, OSG_DRV_STS_DONE);
	/* the mask, in tiles: (8..23, 4..11) */
	ST_EQ(mb_y(8, 4), 0xf0);
	ST_EQ(mb_y(15, 4), 0xf0);
	ST_EQ(mb_y(16, 4), 0xf0);	/* the next tile */
	ST_EQ(mb_y(23, 11), 0xf0);
	ST_EQ(mb_y(24, 4), 0x10);
	ST_EQ(mb_y(8, 12), 0x10);
	ST_EQ(mb_uv(16, 4), UV_EVEN(0x20, 0xe0));
	ST_EQ(mb_uv(17, 4), UV_ODD(0x20, 0xe0));
	ST_EQ(mb_uv(24, 4), 0x80);
	/* the turned graphics */
	for (v = 0; v < 4; v++)
		for (u = 0; u < 2; u++) {
			ST_EQ(mb_y(40 + u, 8 + v), gy[(1 - u) * 4 + v]);
			ST_EQ(mb_y(48 + u, 8 + v), gy[u * 4 + 3 - v]);
		}
	ST_EQ(mb_y(42, 8), 0x10);
	ST_EQ(mb_y(40, 12), 0x10);
	pr_info("osg_selftest: MB targets and turned graphics drawn as programmed\n");
out:
	if (m)
		iounmap(m);
	if (gm)
		iounmap(gm);
	kfree(s);
}

static int __init st_init(void)
{
	regs = ioremap(OSG_REGS, 0x1000);
	if (!regs)
		return -ENOMEM;
	if (single) {
		test_mask_pixels();
		iounmap(regs);
		pr_info("osg_selftest: single fire: %d checks, %d failed\n", checks, failures);
		return failures ? -EINVAL : 0;
	}
	test_put_job();
	test_mask_pixels();
	test_graph_pixels();
	test_mb_pixels();
	test_handles();
	test_flow();
	iounmap(regs);
	pr_info("osg_selftest: %d checks, %d failed\n", checks, failures);
	return failures ? -EINVAL : 0;
}

static void __exit st_exit(void)
{
}

module_init(st_init);
module_exit(st_exit);
MODULE_DESCRIPTION("open_kdrv_osg / open_kflow_osg on-target test");
MODULE_LICENSE("GPL");
