// SPDX-License-Identifier: GPL-2.0
/*
 * osg68_probe.ko: a fixed set of OSG jobs for comparing two OSG stacks
 * on NA51068 -- the vendor's kdrv_osg.ko / kflow_osg.ko and the open
 * ones -- in qemu-bench (nt98323/nt98321, OSG model with trace=on). It
 * only uses symbols both export (osg_drv_ctl_put_job, osg_module_set,
 * usr_alloc_fd / usr_trigger_osg / usr_free_fd) and the NA51068 job
 * layout, so the same module runs on either; it prints each job's status
 * and the engine's list commands come out of the model's trace, to be
 * diffed between the two runs. No checks: it always loads (and unloads).
 *
 *   kdrv=1  engine jobs: every mask / mosaic / graphic variant on every
 *           target format, a list of several jobs, refused jobs
 *   flow=1  kflow_osg windows drawn through em (usr_trigger_osg) on a
 *           4:2:0 raster and a 4:2:0 macroblock picture
 *
 * Memory: the HDAL area from 0x09600000 (physical, not kernel RAM).
 */
#include <linux/completion.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <kdrv_videoosg/osg_drv_ctl.h>
#include <kflow_videoosg/osg_ioctl68.h>
#include <kflow_common/em.h>
#include <kflow_common/usr.h>

#define TGT_PA		0x09600000
#define GRAPH_PA	0x09e00000
#define ROT_PA		0x09f00000
#define TGT_W		1920
#define TGT_H		1080

static int kdrv = 1;
module_param(kdrv, int, 0444);
static int flow = 1;
module_param(flow, int, 0444);

struct pr_head {
	struct osg_drv_job_head head;
	struct osg_drv_job_cfg cfg[8];
	struct completion done;
};

static void pr_done(struct osg_drv_job_head *h)
{
	complete(&container_of(h, struct pr_head, head)->done);
}

static struct pr_head *pr_new(void)
{
	struct pr_head *p = kzalloc(sizeof(*p), GFP_KERNEL);

	if (p) {
		init_completion(&p->done);
		INIT_LIST_HEAD(&p->head.job_list_root);
		p->head.callback = pr_done;
	}
	return p;
}

static struct osg_drv_job_cfg *pr_add(struct pr_head *p, u32 fmt, u32 w, u32 h)
{
	struct osg_drv_job_cfg *c = &p->cfg[p->head.num];

	c->dst_img.addr = TGT_PA;
	c->dst_img.w = w;
	c->dst_img.h = h;
	c->dst_img.fmt = fmt;
	list_add_tail(&c->list, &p->head.job_list_root);
	p->head.num++;
	return c;
}

static int seq;

static void pr_run(struct pr_head *p, const char *what)
{
	enum osg_drv_sts r;
	int i;

	p->head.id = ++seq;
	r = osg_drv_ctl_put_job(&p->head);
	if (r == OSG_DRV_STS_OK && !wait_for_completion_timeout(&p->done, 3 * HZ))
		pr_info("osg68_probe: %d %s: no callback\n", seq, what);
	for (i = 0; i < p->head.num; i++)
		pr_info("osg68_probe: %d %s: put %d job %d sts %u\n", seq, what, r, i,
			p->cfg[i].sts);
}

static void probe_kdrv(void)
{
	static const u32 dst[6] = { OSG_DST_YUV422_PACK, OSG_DST_YUV420_SEM_P, OSG_DST_YUV422_MB,
				    OSG_DST_YUV420_MB, OSG_DST_YUV422_SCE, OSG_DST_YUV420_SCE };
	struct osg_drv_job_cfg *c;
	struct pr_head *p;
	u32 f, b, s, i;

	/* masks: solid / transparent / hollow borders, every target */
	for (f = 0; f < 6; f++)
		for (b = 0; b < 6; b++) {
			p = pr_new();
			if (!p)
				return;
			c = pr_add(p, dst[f], f == 4 || f == 5 ? 1984 : TGT_W, 1088);
			c->op = OSG_DRV_MASK;
			c->mask.disp_x = 64 + 2 * b;
			c->mask.disp_y = 32 + 2 * b;
			c->mask.img_w = 128 + 4 * b;
			c->mask.img_h = 64 + 2 * b;
			c->mask.y0 = 0x10 + b;
			c->mask.y1 = 0x20 + b;
			c->mask.cb = 0x80 + b;
			c->mask.cr = 0x90 + b;
			c->mask.fg_alpha = b < 2 ? 7 - 3 * b : 7;
			c->mask.hollow_en = b >= 2;
			c->mask.hollow_bd_size = b >= 2 ? b - 2 : 0;
			pr_run(p, "mask");
			kfree(p);
		}
	/* mosaics: block sizes, wide windows (strips), y alignment, every target */
	for (f = 0; f < 6; f++)
		for (b = 0; b < 4; b++)
			for (s = 0; s < 2; s++) {
				p = pr_new();
				if (!p)
					return;
				c = pr_add(p, dst[f], 4096, 2160);
				c->op = OSG_DRV_MOSAIC;
				c->mosaic.disp_x = 64;
				c->mosaic.disp_y = s ? 40 : 64;
				c->mosaic.img_w = s ? 3008 : 256;
				c->mosaic.img_h = 128;
				c->mosaic.fg_alpha = 7 - s;
				c->mosaic.block_size = b;
				pr_run(p, "mosaic");
				kfree(p);
			}
	/* graphics: source formats, alphas, colour key, palette, every target */
	for (f = 0; f < 6; f++)
		for (s = 0; s < 5; s++) {
			p = pr_new();
			if (!p)
				return;
			c = pr_add(p, dst[f], TGT_W, 1088);
			c->op = OSG_DRV_GRAPH;
			c->graph.img_addr = GRAPH_PA;
			c->graph.img_w = 64;
			c->graph.img_h = 32;
			c->graph.disp_x = 128 + 2 * s;
			c->graph.disp_y = 64 + 2 * s;
			c->graph.src_fmt = s;
			c->graph.fg_alpha = 7 - s;
			c->graph.bg_alpha = s;
			c->graph.color_key_en = s & 1;
			c->graph.color_key_ref_alpha = s == 3;
			c->graph.color_key = (struct osg_palette_info){ 1, 2, 3, 4 };
			for (i = 0; i < 16; i++)
				c->graph.pal_tab[i] = (struct osg_palette_info){ i, 2 * i, 3 * i, 0xff };
			pr_run(p, "graph");
			kfree(p);
		}
	/* rotated graphics on macroblock targets */
	for (f = 2; f < 4; f++)
		for (s = 0; s < 2; s++) {
			p = pr_new();
			if (!p)
				return;
			c = pr_add(p, dst[f], TGT_W, 1088);
			c->op = OSG_DRV_GRAPH;
			c->graph.img_addr = GRAPH_PA;
			c->graph.img_w = 64;
			c->graph.img_h = 32;
			c->graph.disp_x = 64;
			c->graph.disp_y = 32;
			c->graph.src_fmt = s ? OSG_SRC_ARGB8888 : OSG_SRC_ARGB1555;
			c->graph.rot_mode = s ? OSG_DRV_ROT_90 : OSG_DRV_ROT_270;
			c->graph.rot_addr = ROT_PA;
			c->graph.rot_size = osg_drv_uti_cal_rot_buf_size(c->graph.src_fmt, 64, 32);
			c->graph.fg_alpha = 7;
			pr_run(p, "rot");
			kfree(p);
		}
	/* graphics on SCE targets with a work buffer, and rotated on raster */
	for (f = 0; f < 6; f++)
		for (s = 0; s < 2; s++) {
			p = pr_new();
			if (!p)
				return;
			c = pr_add(p, dst[f], f == 4 || f == 5 ? 1984 : TGT_W, 1088);
			c->op = OSG_DRV_GRAPH;
			c->graph.img_addr = GRAPH_PA;
			c->graph.img_w = 64;
			c->graph.img_h = 32;
			c->graph.disp_x = 64;
			c->graph.disp_y = 32;
			c->graph.src_fmt = s ? OSG_SRC_2BIT_PALETTE : OSG_SRC_ARGB8888;
			c->graph.rot_mode = f < 4 ? OSG_DRV_ROT_90 : OSG_DRV_ROT_0;
			c->graph.rot_addr = ROT_PA;
			c->graph.rot_size = osg_drv_uti_cal_rot_buf_size(c->graph.src_fmt, 64, 32);
			c->graph.fg_alpha = 7;
			pr_run(p, "work");
			kfree(p);
		}
	/* one list of several jobs, one of them refused */
	p = pr_new();
	if (!p)
		return;
	c = pr_add(p, OSG_DST_YUV420_SEM_P, TGT_W, TGT_H);
	c->op = OSG_DRV_MASK;
	c->mask.img_w = 64;
	c->mask.img_h = 32;
	c->mask.fg_alpha = 7;
	c = pr_add(p, OSG_DST_YUV420_SEM_P, TGT_W, TGT_H);
	c->op = OSG_DRV_MASK;
	c->mask.disp_x = 1900;
	c->mask.img_w = 64;
	c->mask.img_h = 32;
	c = pr_add(p, OSG_DST_YUV420_SEM_P, TGT_W, TGT_H);
	c->op = OSG_DRV_MOSAIC;
	c->mosaic.disp_x = 200;
	c->mosaic.img_w = 512;
	c->mosaic.img_h = 64;
	c->mosaic.fg_alpha = 7;
	c = pr_add(p, OSG_DST_YUV420_SEM_P, TGT_W, TGT_H);
	c->op = OSG_DRV_GRAPH;
	c->graph.img_addr = GRAPH_PA;
	c->graph.img_w = 48;
	c->graph.img_h = 32;
	c->graph.disp_x = 1000;
	c->graph.src_fmt = OSG_SRC_ARGB1555;
	c->graph.fg_alpha = 7;
	pr_run(p, "list");
	kfree(p);
	/* odd sizes and positions */
	p = pr_new();
	if (!p)
		return;
	c = pr_add(p, OSG_DST_YUV420_SEM_P, TGT_W, TGT_H);
	c->op = OSG_DRV_MASK;
	c->mask.disp_x = 3;
	c->mask.disp_y = 3;
	c->mask.img_w = 33;
	c->mask.img_h = 17;
	c->mask.fg_alpha = 7;
	pr_run(p, "odd");
	kfree(p);
}

static DECLARE_COMPLETION(pr_usr_done);

static int pr_usr_cb(void *cb_info, void *user_data)
{
	complete(&pr_usr_done);
	return 0;
}

static void probe_flow(void)
{
	struct osg_mask_mosaic_win_t *mw = kcalloc(4, sizeof(*mw), GFP_KERNEL);
	struct osg_window_info_t *gw = kcalloc(4, sizeof(*gw), GFP_KERNEL);
	struct osg_mask_palette_table_t *mp = kzalloc(sizeof(*mp), GFP_KERNEL);
	struct osg_graph_palette_table_t *gp = kzalloc(sizeof(*gp), GFP_KERNEL);
	struct multi_osg_mask_mosaic_win_info_t mi;
	struct multi_osg_window_info_t gi;
	usr_buffer_info_t buf = { .addr_pa = TGT_PA, .size = TGT_W * 1088 * 2 };
	usr_video_frame_info_t info = { 0 };
	usr_osg_param_t prm = { 0 };
	usr_callback_func_t cb = { .callback = pr_usr_cb };
	unsigned int fd, i;
	int r;

	if (!mw || !gw || !mp || !gp)
		goto out;
	fd = usr_alloc_fd(USR_ENTITY_TYPE_OSG, 0, 0, 1);
	for (i = 0; i < 16; i++) {
		mp->tbl[i] = (osg_color_ycbcr_t){ 0x20 + i, 0x21 + i, 0x90 - i, 0x91 - i };
		gp->tbl[i] = (osg_color_argb_t){ 0xff, i, 2 * i, 3 * i };
	}
	pr_info("osg68_probe: flow set mask palette %d\n",
		osg_module_set(IOCTL_OSG_SET_MASK_PALETTE_TABLE, (unsigned long)mp));
	pr_info("osg68_probe: flow set graph palette %d\n",
		osg_module_set(IOCTL_OSG_SET_GRAPH_PALETTE_TABLE, (unsigned long)gp));
	for (i = 0; i < 3; i++) {
		mw[i].enable = 1;
		mw[i].mask_idx = i;
		mw[i].st_pos[0] = (struct osg_mask_mosaic_win_pos_t){ 64 + 200 * i, 32 + 16 * i };
		mw[i].st_pos[1] = (struct osg_mask_mosaic_win_pos_t){ 192 + 200 * i, 32 + 16 * i };
		mw[i].st_pos[2] = (struct osg_mask_mosaic_win_pos_t){ 192 + 200 * i, 96 + 16 * i };
		mw[i].st_pos[3] = (struct osg_mask_mosaic_win_pos_t){ 64 + 200 * i, 96 + 16 * i };
		mw[i].align_type = i;
		mw[i].alpha = 255 - 64 * i;
		mw[i].pal_sel = 2 + i;
		mw[i].line_hit_opt = i == 1;
		mw[i].mask_border_sz = 1;
	}
	mw[2].mosaic_en = 1;
	mw[2].mosaic_blk_sz = (struct osg_mosaic_blk_size_t){ 16, 16 };
	mi = (struct multi_osg_mask_mosaic_win_info_t){ fd, 3, mw };
	pr_info("osg68_probe: flow set masks %d\n",
		osg_module_set(IOCTL_OSG_SET_MULTI_MASK, (unsigned long)&mi));
	for (i = 0; i < 3; i++) {
		gw[i].enable = 1;
		gw[i].osg_idx = i;
		gw[i].st_grap.type = i == 2 ? OSG_SRC_4BIT_PALETTE : i;
		gw[i].st_grap.width = 64;
		gw[i].st_grap.height = 32;
		gw[i].st_grap.pa_addr = GRAPH_PA + i * 0x10000;
		gw[i].st_disp.pos_x = 32 + 300 * i;
		gw[i].st_disp.pos_y = 400 + 16 * i;
		gw[i].st_disp.fg_alpha = 7 - i;
		gw[i].st_disp.bg_alpha = i;
		gw[i].st_disp.align_type = i;
		gw[i].colorkey.enable = i == 1;
		gw[i].colorkey.pal_sel = 3;
	}
	gi = (struct multi_osg_window_info_t){ fd, 3, gw };
	pr_info("osg68_probe: flow set windows %d\n",
		osg_module_set(IOCTL_OSG_SET_MULTI_WINDOW, (unsigned long)&gi));

	info.dim.w = TGT_W;
	info.dim.h = 1088;
	info.type = VPD_BUFTYPE_YUV420_SP;
	r = usr_trigger_osg(fd, &buf, &info, &prm, NULL, NULL);
	pr_info("osg68_probe: flow trigger raster 420 %d\n", r);
	info.type = VPD_BUFTYPE_YUV422;
	r = usr_trigger_osg(fd, &buf, &info, &prm, NULL, NULL);
	pr_info("osg68_probe: flow trigger raster 422 %d\n", r);
	info.type = VPD_BUFTYPE_YUV420_MB;
	r = usr_trigger_osg(fd, &buf, &info, &prm, &cb, NULL);
	pr_info("osg68_probe: flow trigger mb 420 %d\n", r);
	if (!r && !wait_for_completion_timeout(&pr_usr_done, 3 * HZ))
		pr_info("osg68_probe: flow mb 420: no callback\n");
	/* an SCE picture, rotations on an MB picture */
	info.type = VPD_BUFTYPE_YUV420_SCE;
	r = usr_trigger_osg(fd, &buf, &info, &prm, NULL, NULL);
	pr_info("osg68_probe: flow trigger sce 420 %d\n", r);
	info.type = VPD_BUFTYPE_YUV422_MB;
	for (i = 1; i < 4; i++) {
		prm.direction = i;
		r = usr_trigger_osg(fd, &buf, &info, &prm, NULL, NULL);
		pr_info("osg68_probe: flow trigger mb 422 direction %u: %d\n", i, r);
	}
	prm.direction = 0;
	usr_free_fd(fd);

	/*
	 * Drawing order: a second channel, windows set out of index order
	 * (masks idx 1, mosaic idx 0, mask idx 2, mask idx 3 set disabled;
	 * graphics idx 1, 0, 2 and 130, past max_win), each told by its x.
	 */
	fd = usr_alloc_fd(USR_ENTITY_TYPE_OSG, 0, 0, 2);
	memset(mw, 0, 4 * sizeof(*mw));
	for (i = 0; i < 4; i++) {
		static const u8 idx[4] = { 1, 0, 2, 3 };

		mw[i].enable = i != 3;
		mw[i].mask_idx = idx[i];
		mw[i].st_pos[0] = (struct osg_mask_mosaic_win_pos_t){ 100 * (i + 1), 100 };
		mw[i].st_pos[1] = (struct osg_mask_mosaic_win_pos_t){ 100 * (i + 1) + 64, 100 };
		mw[i].st_pos[2] = (struct osg_mask_mosaic_win_pos_t){ 100 * (i + 1) + 64, 164 };
		mw[i].st_pos[3] = (struct osg_mask_mosaic_win_pos_t){ 100 * (i + 1), 164 };
		mw[i].alpha = 255;
		mw[i].pal_sel = i;
	}
	mw[1].mosaic_en = 1;
	mw[1].mosaic_blk_sz = (struct osg_mosaic_blk_size_t){ 8, 8 };
	mi = (struct multi_osg_mask_mosaic_win_info_t){ fd, 4, mw };
	pr_info("osg68_probe: order set masks %d\n",
		osg_module_set(IOCTL_OSG_SET_MULTI_MASK, (unsigned long)&mi));
	memset(gw, 0, 4 * sizeof(*gw));
	for (i = 0; i < 4; i++) {
		static const u8 idx[4] = { 1, 0, 2, 130 };	/* 130: past max_win */

		gw[i].enable = 1;
		gw[i].osg_idx = idx[i];
		gw[i].st_grap.type = OSG_SRC_ARGB1555;
		gw[i].st_grap.width = 32;
		gw[i].st_grap.height = 16;
		gw[i].st_grap.pa_addr = GRAPH_PA;
		gw[i].st_disp.pos_x = 600 + 100 * i;
		gw[i].st_disp.pos_y = 200;
		gw[i].st_disp.fg_alpha = 7;
	}
	gi = (struct multi_osg_window_info_t){ fd, 4, gw };
	pr_info("osg68_probe: order set windows %d\n",
		osg_module_set(IOCTL_OSG_SET_MULTI_WINDOW, (unsigned long)&gi));
	info.type = VPD_BUFTYPE_YUV420_SP;
	r = usr_trigger_osg(fd, &buf, &info, &prm, NULL, NULL);
	pr_info("osg68_probe: order trigger %d\n", r);
	usr_free_fd(fd);
out:
	kfree(mw);
	kfree(gw);
	kfree(mp);
	kfree(gp);
}

static int __init pr_init(void)
{
	if (kdrv)
		probe_kdrv();
	if (flow)
		probe_flow();
	pr_info("osg68_probe: done, %d heads\n", seq);
	return 0;
}

static void __exit pr_exit(void)
{
}

module_init(pr_init);
module_exit(pr_exit);
MODULE_DESCRIPTION("NA51068 OSG job set for comparing OSG stacks (test only)");
MODULE_LICENSE("GPL");
