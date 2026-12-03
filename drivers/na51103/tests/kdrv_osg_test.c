// SPDX-License-Identifier: GPL-2.0
/*
 * Host test of kdrv_osg/osg_logic.h: job checks, register programming,
 * link-list encoding (run against a register file the way qemu-bench's
 * nvt-engine applies a list), mosaic strips, rotation buffer sizes.
 */
#include "host.h"
#include "../kdrv_osg/osg_logic.h"

static u32 regs[OSG_REG_SIZE / 4];

/* apply a list up to its first fire command; returns the commands used, -1 bad */
static int run_job(const struct osg_ll_cmd *c, int max)
{
	int i;

	for (i = 0; i < max; i++) {
		u32 op = c[i].hi >> OSG_LL_OP_SHIFT;

		if (op == 8) {
			if ((c[i].hi & 0xf000) != 0xf000)
				return -1;
			regs[(c[i].hi & 0xffc) / 4] = c[i].lo;
		} else if (op == 2 || op == 3) {
			return i + 1;
		} else {
			return -1;
		}
	}
	return -1;
}

static void base_dst(struct osg_drv_job_cfg *c, u32 fmt, u32 w, u32 h)
{
	memset(c, 0, sizeof(*c));
	c->dst_img.addr = 0x09600000;
	c->dst_img.w = w;
	c->dst_img.h = h;
	c->dst_img.fmt = fmt;
}

static void test_encoding(void)
{
	struct osg_ll_cmd e;

	CHECK_EQ(OSG_LL_WRITE_HI(0x010), 0x8000f010u);
	CHECK_EQ(OSG_LL_WRITE_HI(0x344), 0x8000f344u);
	CHECK_EQ(OSG_LL_FIRE_HI(0), 0x20000000u);
	CHECK_EQ(OSG_LL_FIRE_HI(1), 0x30000000u);
	osg_ll_end(&e, 0x13);
	CHECK_EQ(e.lo, 3);
	CHECK_EQ(e.hi, 0);
	/* probe values: list mode, done once per list, error interrupt */
	CHECK_EQ(osg_glb_init(1, 1), 0x00050003u);
	CHECK_EQ(osg_glb_init(0, 1), 0x00060001u);
}

static void test_utils(void)
{
	CHECK_EQ(osg_glb_rot_mode(OSG_DST_YUV420_SEM_P, OSG_DRV_ROT_0), 0);
	CHECK_EQ(osg_glb_rot_mode(OSG_DST_YUV420_MB, OSG_DRV_ROT_0), 1);
	CHECK_EQ(osg_glb_rot_mode(OSG_DST_YUV422_MB, OSG_DRV_ROT_270), 2);
	CHECK_EQ(osg_glb_rot_mode(OSG_DST_YUV420_MB, OSG_DRV_ROT_90), 3);
	CHECK_EQ(osg_glb_rot_mode(OSG_DST_YUV420_SEM_P, OSG_DRV_ROT_90), -1);
	CHECK_EQ(osg_lofs(OSG_DST_YUV420_SCE, 720), 2);
	CHECK_EQ(osg_lofs(OSG_DST_YUV420_SCE, 704), 0);
	CHECK_EQ(osg_lofs(OSG_DST_YUV420_SEM_P, 720), 0);
	/* 100 x 40 -> 7 x 3 blocks of 16 x 16 */
	CHECK_EQ(osg_rot_buf_size(OSG_SRC_ARGB1555, 100, 40), 21 * 512);
	CHECK_EQ(osg_rot_buf_size(OSG_SRC_ARGB8888, 100, 40), 21 * 1024);
	CHECK_EQ(osg_rot_buf_size(OSG_SRC_1BIT_PALETTE, 100, 40), 21 * 256);
	CHECK_EQ(osg_rot_buf_size(OSG_SRC_2BIT_PALETTE, 100, 40), 21 * 512);
	CHECK_EQ(osg_rot_buf_size(OSG_SRC_4BIT_PALETTE, 100, 40), 21 * 1024);
	CHECK_EQ(osg_rot_buf_size(5, 100, 40), 0);
	/* the boards' max_pattern_width=48 (height 0): no rotation buffer */
	CHECK_EQ(osg_rot_buf_size(OSG_SRC_ARGB1555, 48, 0), 0);
	CHECK_EQ(osg_mosaic_max_w(OSG_DST_YUV420_SEM_P, OSG_MOSAIC_BLK_8X8, 0), 2048);
	CHECK_EQ(osg_mosaic_max_w(OSG_DST_YUV420_SCE, OSG_MOSAIC_BLK_8X8, 0), 4096);
	CHECK_EQ(osg_mosaic_max_w(OSG_DST_YUV420_MB, OSG_MOSAIC_BLK_8X8, 4), 512);
	CHECK_EQ(osg_mosaic_max_w(OSG_DST_YUV420_MB, OSG_MOSAIC_BLK_8X8, 8), 4096);
	CHECK_EQ(osg_mosaic_max_w(OSG_DST_YUV422_MB, OSG_MOSAIC_BLK_16X16, 8), 1024);
	CHECK_EQ(osg_mosaic_max_w(OSG_DST_YUV422_MB, OSG_MOSAIC_BLK_32X32, 0), 2048);
	CHECK_EQ(osg_mosaic_max_w(OSG_DST_YUV422_MB, OSG_MOSAIC_BLK_64X64, 0), 4096);
}

static void test_checks(void)
{
	struct osg_drv_job_cfg c;

	base_dst(&c, OSG_DST_YUV420_SEM_P, 1920, 1080);
	c.op = OSG_DRV_MASK;
	c.mask.disp_x = 100;
	c.mask.disp_y = 50;
	c.mask.img_w = 200;
	c.mask.img_h = 100;
	c.mask.fg_alpha = 7;
	CHECK(osg_cfg_check(&c) == NULL);
	c.mask.disp_y = 51;		/* odd y on 4:2:0 */
	CHECK(osg_cfg_check(&c) != NULL);
	c.mask.disp_y = 50;
	c.mask.img_w = 202;		/* width not 4-aligned */
	CHECK(osg_cfg_check(&c) != NULL);
	c.mask.img_w = 1840;		/* past the right edge */
	CHECK(osg_cfg_check(&c) != NULL);
	c.mask.img_w = 200;
	c.mask.fg_alpha = 8;
	CHECK(osg_cfg_check(&c) != NULL);
	c.mask.fg_alpha = 7;
	c.mask.hollow_bd_size = 4;
	CHECK(osg_cfg_check(&c) != NULL);
	c.mask.hollow_bd_size = 3;
	c.dst_img.addr = 0;
	CHECK(osg_cfg_check(&c) != NULL);

	base_dst(&c, OSG_DST_YUV420_MB, 1920, 1080);	/* 1080 is not 16-aligned */
	c.op = OSG_DRV_MOSAIC;
	c.mosaic.img_w = 64;
	c.mosaic.img_h = 64;
	CHECK(osg_cfg_check(&c) != NULL);
	c.dst_img.h = 1088;
	CHECK(osg_cfg_check(&c) == NULL);
	c.mosaic.block_size = 4;
	CHECK(osg_cfg_check(&c) != NULL);

	base_dst(&c, OSG_DST_YUV420_SEM_P, 1920, 1080);
	c.op = OSG_DRV_GRAPH;
	c.graph.img_addr = 0x09700000;
	c.graph.img_w = 48;
	c.graph.img_h = 32;
	c.graph.src_fmt = OSG_SRC_ARGB1555;
	CHECK(osg_cfg_check(&c) == NULL);
	c.graph.rot_mode = OSG_DRV_ROT_90;	/* raster target cannot rotate */
	CHECK(osg_cfg_check(&c) != NULL);
	c.dst_img.fmt = OSG_DST_YUV420_MB;
	c.dst_img.h = 1088;
	CHECK(osg_cfg_check(&c) != NULL);	/* no rotation buffer */
	c.graph.rot_addr = 0x09800000;
	c.graph.rot_size = osg_rot_buf_size(OSG_SRC_ARGB1555, 48, 32);
	CHECK(osg_cfg_check(&c) == NULL);
	c.graph.disp_x = 1900;		/* rotated: 32 wide on the target, fits */
	CHECK(osg_cfg_check(&c) != NULL);
	c.graph.disp_x = 1888;
	CHECK(osg_cfg_check(&c) == NULL);
	c.graph.src_fmt = 5;
	CHECK(osg_cfg_check(&c) != NULL);
	c.op = 3;
	CHECK(osg_cfg_check(&c) != NULL);
}

static void test_mask_job(void)
{
	struct osg_drv_job_cfg c;
	struct osg_ll_cmd l[OSG_MAX_CMDS_PER_SEG + 1];
	int n, used;

	base_dst(&c, OSG_DST_YUV420_SEM_P, 1920, 1080);
	c.op = OSG_DRV_MASK;
	c.mask.disp_x = 100;
	c.mask.disp_y = 50;
	c.mask.img_w = 200;
	c.mask.img_h = 100;
	c.mask.hollow_en = 1;
	c.mask.hollow_bd_size = OSG_HOLLOW_BD_6PIX;
	c.mask.y0 = 0x10;
	c.mask.y1 = 0x11;
	c.mask.cb = 0x80;
	c.mask.cr = 0x81;
	c.mask.fg_alpha = 5;
	CHECK_EQ(osg_cfg_segments(&c), 1);
	n = osg_ll_job(&c, 0, osg_glb_init(1, 1), 0, l);
	CHECK_EQ(n, 10);		/* 9 writes + fire */
	CHECK_EQ(l[0].hi, 0x8000f000u);
	CHECK_EQ(l[n - 1].hi, 0x20000000u);
	memset(regs, 0, sizeof(regs));
	used = run_job(l, n);
	CHECK_EQ(used, n);
	/* list mode kept, mask op, 4:2:0 */
	CHECK_EQ(regs[OSG_GLB / 4], 0x00050003u | (1u << 7) | OSG_GLB_IMG_420);
	CHECK_EQ(regs[OSG_TAR1 / 4], 0x09600000u);
	CHECK_EQ(regs[OSG_TAR0 / 4], 1080);
	CHECK_EQ(regs[OSG_TAR2 / 4], 1920);
	CHECK_EQ(regs[OSG_GRA1 / 4], 200 | (100u << 16));
	CHECK_EQ(regs[OSG_DSP0 / 4], 100 | (50u << 16));
	CHECK_EQ(regs[OSG_MSK / 4], 0x11811080u);	/* cb y0 cr y1 */
	CHECK_EQ(regs[OSG_DSP1 / 4], (5u << 4) | (1u << 16) | (2u << 17));
	CHECK_EQ(regs[OSG_ADDR_H / 4], 0);
}

static void test_graph_job(void)
{
	struct osg_drv_job_cfg c;
	struct osg_reg_write w[OSG_MAX_WRITES];
	struct osg_ll_cmd l[OSG_MAX_CMDS_PER_SEG + 1];
	int i, n, rot, used;

	base_dst(&c, OSG_DST_YUV420_MB, 1920, 1088);
	c.dst_img.addr = 0x09600002;	/* low bits dropped */
	c.op = OSG_DRV_GRAPH;
	c.graph.img_addr = 0x09700004;
	c.graph.img_w = 48;
	c.graph.img_h = 32;
	c.graph.disp_x = 16;
	c.graph.disp_y = 8;
	c.graph.src_fmt = OSG_SRC_4BIT_PALETTE;
	c.graph.rot_mode = OSG_DRV_ROT_270;
	c.graph.rot_addr = 0x09800000;
	c.graph.rot_size = 0x1800;	/* 3 x 2 blocks of 1 KiB */
	c.graph.fg_alpha = 7;
	c.graph.bg_alpha = 2;
	c.graph.color_key_en = 1;
	c.graph.color_key_ref_alpha = 1;
	c.graph.color_key = (struct osg_palette_info){ 1, 2, 3, 4 };
	for (i = 0; i < 16; i++)
		c.graph.pal_tab[i] = (struct osg_palette_info){ i, i + 1, i + 2, 0xff };
	CHECK(osg_cfg_check(&c) == NULL);
	n = osg_job_writes(&c, 0, osg_glb_init(1, 1), 1, w, &rot);
	CHECK_EQ(n, 27);		/* 8 + key + 16 palette + addr hi + rot buffer */
	CHECK_EQ(rot, 1);
	CHECK_EQ(w[0].off, OSG_GLB);
	CHECK_EQ(w[1].off, OSG_TAR1);
	CHECK_EQ(w[4].off, OSG_GRA0);
	CHECK_EQ(w[8].off, OSG_CKEY);
	CHECK_EQ(w[9].off, OSG_PAL(0));
	CHECK_EQ(w[24].off, OSG_PAL(15));
	CHECK_EQ(w[25].off, OSG_ADDR_H);
	CHECK_EQ(w[26].off, OSG_ROT);
	n = osg_ll_job(&c, 0, osg_glb_init(1, 1), 1, l);
	CHECK_EQ(n, 29);
	CHECK_EQ(l[27].hi, 0x30000000u);	/* rotation pass */
	CHECK_EQ(l[28].hi, 0x20000000u);	/* blend pass */
	memset(regs, 0, sizeof(regs));
	used = run_job(l, n);
	CHECK_EQ(used, 28);		/* stops at the first fire */
	CHECK_EQ(regs[OSG_GLB / 4], 0x00050003u | OSG_GLB_KEY_ALPHA | OSG_GLB_GRAPH_DROP |
		 OSG_GLB_IMG_420 | (2u << OSG_GLB_ROT_SHIFT) | OSG_GLB_KEY_EN |
		 (4u << OSG_GLB_GTYPE_SHIFT));
	CHECK_EQ(regs[OSG_TAR1 / 4], 0x09600000u);
	CHECK_EQ(regs[OSG_GRA0 / 4], 0x09700000u);
	CHECK_EQ(regs[OSG_GRA1 / 4], 48 | (32u << 16));
	CHECK_EQ(regs[OSG_DSP0 / 4], 16 | (8u << 16));
	CHECK_EQ(regs[OSG_DSP1 / 4], 2 | (7u << 4));
	CHECK_EQ(regs[OSG_CKEY / 4], 0x04030201u);
	CHECK_EQ(regs[OSG_PAL(3) / 4], 0xff050403u);
	CHECK_EQ(regs[OSG_ROT / 4], 0x09800000u);

	/* ARGB8888, no key, no rotation: 9 writes */
	c.graph.src_fmt = OSG_SRC_ARGB8888;
	c.graph.color_key_en = 0;
	c.graph.color_key_ref_alpha = 0;
	c.graph.rot_mode = OSG_DRV_ROT_0;
	n = osg_job_writes(&c, 0, osg_glb_init(1, 1), 0, w, &rot);
	CHECK_EQ(n, 9);
	CHECK_EQ(rot, 0);
	CHECK_EQ(w[0].val, 0x00050003u | OSG_GLB_IMG_420 | (1u << OSG_GLB_ROT_SHIFT) |
		 (1u << OSG_GLB_GTYPE_SHIFT));
	/* the single-fire base value keeps its interrupt mode, never the fire bits */
	n = osg_job_writes(&c, 0, osg_glb_init(0, 1) | OSG_GLB_FIRE | OSG_GLB_GRAPH_ROT, 0, w,
			   &rot);
	CHECK_EQ(w[0].val & (OSG_GLB_FIRE | OSG_GLB_GRAPH_ROT | OSG_GLB_PROC_LL), 0);
	CHECK_EQ((w[0].val >> OSG_GLB_DONE_SHIFT) & 3, 2);
}

static void test_mosaic_strips(void)
{
	struct osg_drv_job_cfg c;
	struct osg_ll_cmd l[2 * OSG_MAX_CMDS_PER_SEG + 1];
	int n, k;

	base_dst(&c, OSG_DST_YUV420_SEM_P, 3840, 2160);
	c.op = OSG_DRV_MOSAIC;
	c.mosaic.disp_x = 100;
	c.mosaic.disp_y = 10;
	c.mosaic.img_w = 3000;
	c.mosaic.img_h = 64;
	c.mosaic.fg_alpha = 7;
	c.mosaic.block_size = OSG_MOSAIC_BLK_8X8;
	CHECK(osg_cfg_check(&c) == NULL);
	CHECK_EQ(osg_cfg_segments(&c), 2);
	n = osg_ll_job(&c, 0, osg_glb_init(1, 1), 0, l);
	k = osg_ll_job(&c, 1, osg_glb_init(1, 1), 0, &l[n]);
	CHECK_EQ(n, 9);
	CHECK_EQ(k, 9);
	osg_ll_end(&l[n + k], 0);
	memset(regs, 0, sizeof(regs));
	CHECK_EQ(run_job(l, n), n);
	CHECK_EQ(regs[OSG_GRA1 / 4], 2048 | (64u << 16));
	CHECK_EQ(regs[OSG_DSP0 / 4], 100 | (10u << 16));
	CHECK_EQ(regs[OSG_DSP1 / 4], 7u << 4);
	CHECK_EQ(regs[OSG_GLB / 4] >> OSG_GLB_DISP_SHIFT & 3, OSG_DRV_MOSAIC);
	CHECK_EQ(run_job(&l[n], k), k);
	CHECK_EQ(regs[OSG_GRA1 / 4], 952 | (64u << 16));
	CHECK_EQ(regs[OSG_DSP0 / 4], 2148 | (10u << 16));
	c.mosaic.block_size = OSG_MOSAIC_BLK_32X32;
	CHECK_EQ(osg_cfg_segments(&c), 1);
	n = osg_ll_job(&c, 0, osg_glb_init(1, 1), 0, l);
	memset(regs, 0, sizeof(regs));
	run_job(l, n);
	CHECK_EQ(regs[OSG_DSP1 / 4], (7u << 4) | (2u << 20));
}

int main(void)
{
	test_encoding();
	test_utils();
	test_checks();
	test_mask_job();
	test_graph_job();
	test_mosaic_strips();
	TEST_DONE();
}
