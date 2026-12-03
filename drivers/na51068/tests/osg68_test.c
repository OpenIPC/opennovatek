// SPDX-License-Identifier: GPL-2.0
/*
 * Host test of what is NA51068's own in open_kdrv_osg / open_kflow_osg
 * (the shared logic: ../../na51103/tests/kdrv_osg_test.c, kflow_osg_test.c):
 * the SDK job layout, no address bits 35:32, the list end tag, graphics on
 * macroblock targets (always the rotation pass, a work buffer required),
 * the init command, the HW spec's refused buffer types and the unchecked
 * window sets. The expected lists are the vendor kdrv_osg.ko 1.02.2's, as
 * recorded in qemu-bench (see kdrv_osg/README.md).
 */
#include "host.h"
#include <stddef.h>
#include "../../na51103/kdrv_osg/osg_logic.h"
#include "../../na51103/kflow_osg/osg_flow_logic.h"
#include <kflow_videoosg/osg_ioctl68.h>

static void dst(struct osg_drv_job_cfg *c, u32 fmt, u32 w, u32 h)
{
	memset(c, 0, sizeof(*c));
	c->dst_img.addr = 0x09600000;
	c->dst_img.w = w;
	c->dst_img.h = h;
	c->dst_img.fmt = fmt;
}

static void test_layout(void)
{
	/* the SDK's (and the vendor modules') offsets up to the status */
	CHECK_EQ(offsetof(struct osg_drv_job_cfg, dst_img.addr), 0x04);
	CHECK_EQ(offsetof(struct osg_drv_job_cfg, dst_img.w), 0x08);
	CHECK_EQ(offsetof(struct osg_drv_job_cfg, dst_img.fmt), 0x0c);
	CHECK_EQ(offsetof(struct osg_drv_job_cfg, graph.img_addr), 0x10);
	CHECK_EQ(offsetof(struct osg_drv_job_cfg, graph.img_w), 0x18);
	CHECK_EQ(offsetof(struct osg_drv_job_cfg, graph.rot_addr), 0x24);
	CHECK_EQ(offsetof(struct osg_drv_job_cfg, graph.color_key_en), 0x34);
	CHECK_EQ(offsetof(struct osg_drv_job_cfg, graph.pal_tab), 0x3a);
	CHECK_EQ(offsetof(struct osg_drv_job_cfg, mask.y0), 0x20);
	CHECK_EQ(offsetof(struct osg_drv_job_cfg, mosaic.block_size), 0x1c);
	CHECK_EQ(offsetof(struct osg_drv_job_cfg, sts), 0x7c);
	CHECK_EQ(sizeof(struct osg_init_drv_parameter_t), 32);
	CHECK_EQ(IOCTL_OSG_INIT_DRIVER, 0xc0204b01u);
}

/* the commands of one job's list segment */
static int job(const struct osg_drv_job_cfg *c, struct osg_ll_cmd *cmd)
{
	return osg_ll_job(c, 0, 0x00050003, 0, cmd);
}

static int has_write(const struct osg_ll_cmd *cmd, int n, u32 off, u32 *val)
{
	int i;

	for (i = 0; i < n; i++)
		if (cmd[i].hi == OSG_LL_WRITE_HI(off)) {
			if (val)
				*val = cmd[i].lo;
			return 1;
		}
	return 0;
}

static void test_kdrv(void)
{
	struct osg_ll_cmd cmd[OSG_MAX_CMDS_PER_SEG];
	struct osg_drv_job_cfg c;
	u32 v = 0;
	int n;

	/* a mask on 4:2:0 raster: the vendor's 8 writes, no 0x344, then the fire */
	dst(&c, OSG_DST_YUV420_SEM_P, 1920, 1088);
	c.op = OSG_DRV_MASK;
	c.mask.disp_x = 64;
	c.mask.disp_y = 32;
	c.mask.img_w = 128;
	c.mask.img_h = 64;
	c.mask.y0 = 0x10;
	c.mask.y1 = 0x20;
	c.mask.cb = 0x80;
	c.mask.cr = 0x90;
	c.mask.fg_alpha = 7;
	CHECK(!osg_cfg_check(&c));
	n = job(&c, cmd);
	CHECK_EQ(n, 9);
	CHECK(!has_write(cmd, n, OSG_ADDR_H, NULL));
	CHECK_EQ(cmd[0].hi, 0x8000f000u);
	CHECK_EQ(cmd[0].lo, 0x00052083u);
	CHECK_EQ(cmd[6].hi, 0x8000f028u);
	CHECK_EQ(cmd[6].lo, 0x20901080u);	/* cb y0 cr y1 */
	CHECK_EQ(cmd[8].hi, 0x20000000u);
	CHECK_EQ(OSG_LL_END_TAG(5), 0);

	/* a graphic on a macroblock target: refused without a work buffer ... */
	dst(&c, OSG_DST_YUV420_MB, 1920, 1088);
	c.op = OSG_DRV_GRAPH;
	c.graph.img_addr = 0x09e00000;
	c.graph.img_w = 64;
	c.graph.img_h = 32;
	c.graph.disp_x = 64;
	c.graph.disp_y = 32;
	c.graph.fg_alpha = 7;
	CHECK(osg_cfg_check(&c) != NULL);
	/* ... and with one, unrotated, it still takes the rotation pass */
	c.graph.rot_addr = 0x04f00000;
	CHECK(!osg_cfg_check(&c));
	n = job(&c, cmd);
	CHECK(has_write(cmd, n, OSG_ROT, &v));
	CHECK_EQ(v, 0x04f00000);
	CHECK(has_write(cmd, n, OSG_GLB, &v));
	CHECK_EQ(v, 0x00056003u);		/* MB, 4:2:0, unrotated */
	CHECK_EQ(cmd[n - 2].hi, 0x30000000u);	/* rotation pass */
	CHECK_EQ(cmd[n - 1].hi, 0x20000000u);
	CHECK(!has_write(cmd, n, OSG_ADDR_H, NULL));

	/* the same graphic on a raster target: one pass, no ROT */
	dst(&c, OSG_DST_YUV420_SEM_P, 1920, 1088);
	c.op = OSG_DRV_GRAPH;
	c.graph.img_addr = 0x09e00000;
	c.graph.img_w = 64;
	c.graph.img_h = 32;
	c.graph.fg_alpha = 7;
	CHECK(!osg_cfg_check(&c));
	n = job(&c, cmd);
	CHECK(!has_write(cmd, n, OSG_ROT, NULL));
	CHECK_EQ(cmd[n - 1].hi, 0x20000000u);
	CHECK(cmd[n - 2].hi != 0x30000000u);
}

static void test_flow(void)
{
	struct osg_graph_palette_table_t pal;
	struct osg_graph_colorkey_table_t ck;
	struct osg_window_info_t w;
	struct osg_mask_mosaic_win_t m;
	struct osg_target t = { OSG_DST_YUV420_MB, 1920, 1088, OSG_DRV_ROT_0, 0x09600000,
				0, 0, 0 };
	struct osg_rot_buf rb = { 0x04f00000, 491520, 0 };
	struct osg_drv_job_cfg c;
	KFLOW_OSG_HW_SPEC_INFO s;

	memset(&pal, 0, sizeof(pal));
	memset(&ck, 0, sizeof(ck));
	memset(&w, 0, sizeof(w));
	w.enable = 1;
	w.st_grap.type = OSG_SRC_ARGB1555;
	w.st_grap.width = 64;
	w.st_grap.height = 32;
	w.st_grap.pa_addr = 0x09e00000;
	w.st_disp.pos_x = 32;
	w.st_disp.pos_y = 400;
	w.st_disp.fg_alpha = 7;
	/* MB target, unrotated: the work buffer goes with the graphic */
	CHECK_EQ(osg_graph_cfg(&w, &t, &pal, &ck, &rb, &c), 0);
	CHECK_EQ(c.graph.rot_mode, OSG_DRV_ROT_0);
	CHECK_EQ(c.graph.rot_addr, 0x04f00000);
	CHECK(!osg_cfg_check(&c));
	/* none: the window cannot be drawn */
	CHECK_EQ(osg_graph_cfg(&w, &t, &pal, &ck, NULL, &c), -1);
	/* raster: no buffer needed */
	t.fmt = OSG_DST_YUV420_SEM_P;
	CHECK_EQ(osg_graph_cfg(&w, &t, &pal, &ck, NULL, &c), 0);
	CHECK_EQ(c.graph.rot_addr, 0);

	/* window sets are stored as given */
	w.osg_idx = 130;
	w.st_grap.pa_addr = 0;
	CHECK(!osg_graph_win_check(&w, 128));
	memset(&m, 0, sizeof(m));
	m.enable = 1;
	m.mask_idx = 200;
	m.pal_sel = 20;
	CHECK(!osg_mask_win_check(&m, 16));

	/* HW spec: only the six buffer types */
	memset(&s, 0, sizeof(s));
	s.op = OSG_OP_GRAPH;
	s.tar_type = 0x10;
	CHECK(!osg_hwspec_info(&s));
	CHECK_EQ(s.src_align_lv.y, 2);
	s.tar_type = 0x13;
	CHECK(osg_hwspec_info(&s) != NULL);
	s.tar_type = 0;
	CHECK(osg_hwspec_info(&s) != NULL);
}

static void test_init(void)
{
	struct osg_init_drv_parameter_t p;
	struct osg68_params o = { 1, 2, 3, 4, 5, 6, 7 };

	CHECK_EQ(osg68_init_apply(NULL, &o), 0);
	CHECK_EQ(o.max_win, 7);
	memset(&p, 0, sizeof(p));
	p.parameter_size = 16;
	CHECK_EQ(osg68_init_apply(&p, &o), -1);
	CHECK_EQ(o.max_win, 7);
	p.parameter_size = 32;
	p.osg_driver_parameter.max_pattern_width = 2560;
	p.osg_driver_parameter.max_pattern_height = 96;
	p.osg_driver_parameter.max_minor = 32;
	p.osg_driver_parameter.max_win = 128;
	CHECK_EQ(osg68_init_apply(&p, &o), 0);
	CHECK_EQ(o.max_pattern_width, 2560);
	CHECK_EQ(o.max_pattern_height, 96);
	CHECK_EQ(o.max_minor, 32);
	CHECK_EQ(o.max_win, 128);
	CHECK_EQ(o.idn, 0);			/* zeros too, as the vendor */

	CHECK(osg68_cmd_known(IOCTL_OSG_INIT_DRIVER));
	CHECK(osg68_cmd_known(IOCTL_OSG_SET_MULTI_WINDOW));
	CHECK(osg68_cmd_known(IOCTL_OSG_GET_HW_SPEC_ROT));
	CHECK(!osg68_cmd_known(IOCTL_OSG_INIT));	/* NA51103's */
	CHECK(!osg68_cmd_known(IOCTL_OSG_UNINIT));
	CHECK(!osg68_cmd_known(0xc0044b4d));
}

int main(void)
{
	test_layout();
	test_kdrv();
	test_flow();
	test_init();
	TEST_DONE();
}
