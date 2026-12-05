// SPDX-License-Identifier: GPL-2.0
/*
 * Host test of kflow_osg/osg_flow_logic.h: em job properties, buffer
 * sizes, alpha steps, placement (alignment, rotation), windows -> engine
 * jobs, the hardware-limit tables, window checks, fd -> channel.
 */
#include "host.h"
#include "../kflow_osg/osg_flow_logic.h"
#include <nvt_abi.h>

/* the user ABI, AArch32 / AArch64 vendor (the host checks the latter) */
NVT_ABI_SIZE(struct osg_window_info_t, 56, 72);
NVT_ABI_OFFSET(struct osg_window_info_t, st_grap.pa_addr, 20, 24);
NVT_ABI_OFFSET(struct osg_window_info_t, colorkey.pal_sel, 52, 64);
NVT_ABI_SIZE(struct osg_mask_mosaic_win_t, 56, 56);
NVT_ABI_SIZE(struct multi_osg_window_info_t, 12, 16);
NVT_ABI_VALUE(IOCTL_OSG_SET_MULTI_MASK, 0xc00c4b03, 0xc0104b03);
NVT_ABI_VALUE(IOCTL_OSG_INIT, 0x40044bcb, 0x40084bcb);

/* the AArch32 layouts a 32-bit caller of the AArch64 kernel uses (compat) */
static_assert(sizeof(struct osg_window_info32_t) == 56, "window32");
static_assert(offsetof(struct osg_window_info32_t, st_grap.pa_addr) == 20, "window32 pa");
static_assert(offsetof(struct osg_window_info32_t, st_disp.align_type) == 40, "window32 align");
static_assert(offsetof(struct osg_window_info32_t, colorkey.pal_sel) == 52, "window32 pal");
static_assert(sizeof(struct multi_osg_window_info32_t) == 12, "multi32");
static_assert(sizeof(struct multi_osg_mask_mosaic_win_info32_t) == 12, "multimask32");
static_assert(IOCTL_OSG_SET_MULTI_WINDOW32 == 0xc00c4b02, "SET_MULTI_WINDOW32");
static_assert(IOCTL_OSG_GET_MULTI_MASK32 == 0xc00c4b67, "GET_MULTI_MASK32");
static_assert(IOCTL_OSG_INIT32 == 0x40044bcb, "INIT32");

static void prop(struct video_property_t *p, u32 id, u32 v, u32 pch)
{
	p->id = id;
	p->value = v;
	p->pch = pch;
}

static void test_parse(void)
{
	struct video_property_t p[6];
	struct video_properties_t props = { 6, p };
	struct video_buf_t buf;
	struct osg_target t;

	memset(p, 0, sizeof(p));
	memset(&buf, 0, sizeof(buf));
	prop(&p[0], OSG_PROP_SRC_FMT, OSG_BT_YUV420, 0);
	prop(&p[1], OSG_PROP_SRC_BG_DIM, (1920u << 16) | 1080, 0);
	prop(&p[2], OSG_PROP_PARAM_1, 0x12, 0);	/* [3:0] = 2: 90 degrees */
	prop(&p[3], OSG_PROP_SRC_FMT, OSG_BT_YUV422, 0);	/* only the first counts */
	buf.addr_pa = 0x09600000;
	buf.size = 1920 * 1080 * 3 / 2;
	CHECK(osg_parse_job(&props, &buf, &t) == NULL);
	CHECK_EQ(t.fmt, OSG_DST_YUV420_SEM_P);
	CHECK_EQ(t.w, 1920);
	CHECK_EQ(t.h, 1080);
	CHECK_EQ(t.rot, OSG_DRV_ROT_90);
	CHECK_EQ(t.pa, 0x09600000);
	buf.size--;
	CHECK(osg_parse_job(&props, &buf, &t) != NULL);
	buf.size++;
	buf.addr_pa = 0;
	CHECK(osg_parse_job(&props, &buf, &t) != NULL);
	buf.addr_pa = 0x09600000;
	prop(&p[2], OSG_PROP_PARAM_1, 7, 0);		/* out of range: no rotation */
	CHECK(osg_parse_job(&props, &buf, &t) == NULL);
	CHECK_EQ(t.rot, 0);
	prop(&p[1], OSG_PROP_SRC_BG_DIM, (1920u << 16) | 1080, 1);	/* other channel */
	CHECK(osg_parse_job(&props, &buf, &t) != NULL);
	prop(&p[1], OSG_PROP_SRC_BG_DIM, (8192u << 16) | 1080, 0);	/* past TAR2's 13 bits */
	CHECK(osg_parse_job(&props, &buf, &t) != NULL);
	prop(&p[1], 0, 0, 0);				/* list ends before the dim */
	prop(&p[2], OSG_PROP_SRC_BG_DIM, (64u << 16) | 64, 0);
	CHECK(osg_parse_job(&props, &buf, &t) != NULL);
}

static void test_sizes(void)
{
	int known;

	CHECK_EQ(osg_dstfmt(0x10, &known), OSG_DST_YUV420_SEM_P);
	CHECK_EQ(osg_dstfmt(0x11, &known), OSG_DST_YUV420_SCE);
	CHECK_EQ(osg_dstfmt(0x12, &known), OSG_DST_YUV420_MB);
	CHECK_EQ(osg_dstfmt(0x20, &known), OSG_DST_YUV422_PACK);
	CHECK_EQ(osg_dstfmt(0x21, &known), OSG_DST_YUV422_SCE);
	CHECK_EQ(osg_dstfmt(0x22, &known), OSG_DST_YUV422_MB);
	CHECK(known);
	CHECK_EQ(osg_dstfmt(0x31, &known), OSG_DST_YUV422_PACK);
	CHECK(!known);
	CHECK_EQ(osg_buf_size(OSG_DST_YUV422_PACK, 1923, 1081), 1920 * 1080 * 2);
	CHECK_EQ(osg_buf_size(OSG_DST_YUV420_SEM_P, 1920, 1080), 1920 * 1080 * 3 / 2);
	CHECK_EQ(osg_buf_size(OSG_DST_YUV422_MB, 1920, 1088), 1920 * 1088 * 2);
	CHECK_EQ(osg_buf_size(OSG_DST_YUV420_MB, 1920, 1088), 1920 * 1088 * 3 / 2);
	CHECK_EQ(osg_buf_size(OSG_DST_YUV422_SCE, 1920, 1080), 60 * 1080 * 48);
	CHECK_EQ(osg_buf_size(OSG_DST_YUV420_SCE, 1920, 1080), 90 * 1080 * 24);
	CHECK_EQ(osg_buf_size(6, 64, 64), 0);
	/* no 32-bit wrap: 65528 x 65534 x 2 is past 4 GiB */
	CHECK_EQ(osg_buf_size(OSG_DST_YUV422_PACK, 65528, 65534), 65528ull * 65534 * 2);
	CHECK_EQ(osg_alpha8(0), 0);
	CHECK_EQ(osg_alpha8(32), 0);
	CHECK_EQ(osg_alpha8(33), 1);
	CHECK_EQ(osg_alpha8(64), 1);
	CHECK_EQ(osg_alpha8(65), 2);
	CHECK_EQ(osg_alpha8(224), 6);
	CHECK_EQ(osg_alpha8(225), 7);
	CHECK_EQ(osg_alpha8(255), 7);
	CHECK_EQ(osg_alpha8(1000), 7);
}

static void test_align(void)
{
	struct osg_rect in = { 10, 20, 100, 50 }, r;
	u32 a;

	CHECK_EQ(osg_align_rect(1920, 1080, OSG_ALIGN_TOP_LEFT, &in, &r), 0);
	CHECK(r.x == 10 && r.y == 20 && r.w == 100 && r.h == 50);
	CHECK_EQ(osg_align_rect(1920, 1080, OSG_ALIGN_TOP_CENTER, &in, &r), 0);
	CHECK(r.x == 910 && r.y == 20);
	CHECK_EQ(osg_align_rect(1920, 1080, OSG_ALIGN_TOP_RIGHT, &in, &r), 0);
	CHECK(r.x == 1810 && r.y == 20);
	CHECK_EQ(osg_align_rect(1920, 1080, OSG_ALIGN_BOTTOM_LEFT, &in, &r), 0);
	CHECK(r.x == 10 && r.y == 1010);
	CHECK_EQ(osg_align_rect(1920, 1080, OSG_ALIGN_BOTTOM_CENTER, &in, &r), 0);
	CHECK(r.x == 910 && r.y == 1010);
	CHECK_EQ(osg_align_rect(1920, 1080, OSG_ALIGN_BOTTOM_RIGHT, &in, &r), 0);
	CHECK(r.x == 1810 && r.y == 1010);
	CHECK_EQ(osg_align_rect(1920, 1080, OSG_ALIGN_CENTER, &in, &r), 0);
	CHECK(r.x == 910 && r.y == 515);
	CHECK_EQ(osg_align_rect(100, 1080, OSG_ALIGN_TOP_RIGHT, &in, &r), -1);
	CHECK_EQ(osg_align_rect(1920, 60, OSG_ALIGN_BOTTOM_LEFT, &in, &r), -1);
	CHECK_EQ(osg_align_rect(1920, 1080, 7, &in, &r), -1);

	/* rotation: corners move, w and h swap; no rotation leaves it alone */
	CHECK_EQ(osg_rot_rect(1920, 1088, OSG_ALIGN_TOP_RIGHT, &in, OSG_DRV_ROT_0, &a, &r), 0);
	CHECK(a == OSG_ALIGN_TOP_RIGHT && r.x == 10 && r.w == 100);
	CHECK_EQ(osg_rot_rect(1920, 1088, OSG_ALIGN_TOP_LEFT, &in, OSG_DRV_ROT_270, &a, &r), 0);
	CHECK(a == OSG_ALIGN_BOTTOM_LEFT && r.x == 20 && r.y == 10 && r.w == 50 && r.h == 100);
	CHECK_EQ(osg_rot_rect(1920, 1088, OSG_ALIGN_TOP_LEFT, &in, OSG_DRV_ROT_90, &a, &r), 0);
	CHECK_EQ(a, OSG_ALIGN_TOP_RIGHT);
	CHECK_EQ(osg_rot_rect(1920, 1088, OSG_ALIGN_BOTTOM_RIGHT, &in, OSG_DRV_ROT_270, &a, &r), 0);
	CHECK_EQ(a, OSG_ALIGN_TOP_RIGHT);
	CHECK_EQ(osg_rot_rect(1920, 1088, OSG_ALIGN_BOTTOM_RIGHT, &in, OSG_DRV_ROT_90, &a, &r), 0);
	CHECK_EQ(a, OSG_ALIGN_BOTTOM_LEFT);
	CHECK_EQ(osg_rot_rect(1920, 1088, OSG_ALIGN_TOP_CENTER, &in, OSG_DRV_ROT_270, &a, &r), 0);
	CHECK(a == OSG_ALIGN_TOP_LEFT && r.x == 20 && r.y == (1088 - 100) / 2);
	CHECK_EQ(osg_rot_rect(1920, 1088, OSG_ALIGN_TOP_CENTER, &in, OSG_DRV_ROT_90, &a, &r), 0);
	CHECK(a == OSG_ALIGN_TOP_LEFT && r.x == 1920 - 50 - 20 && r.y == 494);
	CHECK_EQ(osg_rot_rect(1920, 1088, OSG_ALIGN_BOTTOM_CENTER, &in, OSG_DRV_ROT_270, &a, &r), 0);
	CHECK(r.x == 1850 && r.y == 494);
	CHECK_EQ(osg_rot_rect(1920, 1088, OSG_ALIGN_BOTTOM_CENTER, &in, OSG_DRV_ROT_90, &a, &r), 0);
	CHECK(r.x == 20);
	CHECK_EQ(osg_rot_rect(1920, 1088, OSG_ALIGN_CENTER, &in, OSG_DRV_ROT_90, &a, &r), 0);
	CHECK(a == OSG_ALIGN_TOP_LEFT && r.x == 935 && r.y == 494);
	CHECK_EQ(osg_rot_rect(40, 1088, OSG_ALIGN_CENTER, &in, OSG_DRV_ROT_90, &a, &r), -1);
	CHECK_EQ(osg_rot_rect(1920, 60, OSG_ALIGN_TOP_CENTER, &in, OSG_DRV_ROT_90, &a, &r), -1);
}

static void test_mask_cfg(void)
{
	struct osg_mask_palette_table_t pal;
	struct osg_mask_mosaic_win_t m;
	struct osg_target t = { OSG_DST_YUV420_SEM_P, 1920, 1080, 0, 0x09600000, 0, 0, 0 };
	struct osg_drv_job_cfg c;
	int i;

	for (i = 0; i < 16; i++)
		pal.tbl[i] = (osg_color_ycbcr_t){ 0x10 + i, 0x20 + i, 0x30 + i, 0x40 + i };
	memset(&m, 0, sizeof(m));
	m.enable = 1;
	m.mask_idx = 1;
	m.st_pos[0] = (struct osg_mask_mosaic_win_pos_t){ 100, 50 };
	m.st_pos[1] = (struct osg_mask_mosaic_win_pos_t){ 300, 50 };
	m.st_pos[2] = (struct osg_mask_mosaic_win_pos_t){ 300, 150 };
	m.st_pos[3] = (struct osg_mask_mosaic_win_pos_t){ 100, 150 };
	m.align_type = OSG_ALIGN_TOP_LEFT;
	m.alpha = 255;
	m.line_hit_opt = 1;
	m.pal_sel = 3;
	m.mask_border_sz = 2;
	CHECK_EQ(osg_mask_cfg(&m, &t, &pal, &c), 0);
	CHECK_EQ(c.op, OSG_DRV_MASK);
	CHECK_EQ(c.dst_img.addr, 0x09600000);
	CHECK_EQ(c.dst_img.fmt, OSG_DST_YUV420_SEM_P);
	CHECK(c.mask.disp_x == 100 && c.mask.disp_y == 50);
	CHECK(c.mask.img_w == 200 && c.mask.img_h == 100);
	CHECK_EQ(c.mask.hollow_en, 1);
	CHECK_EQ(c.mask.hollow_bd_size, 2);
	CHECK(c.mask.y0 == 0x13 && c.mask.y1 == 0x23 && c.mask.cb == 0x33 && c.mask.cr == 0x43);
	CHECK_EQ(c.mask.fg_alpha, 7);
	m.mosaic_en = 1;
	m.mosaic_blk_sz = (struct osg_mosaic_blk_size_t){ 32, 32 };
	m.alpha = 100;
	m.align_type = OSG_ALIGN_BOTTOM_RIGHT;
	CHECK_EQ(osg_mask_cfg(&m, &t, &pal, &c), 0);
	CHECK_EQ(c.op, OSG_DRV_MOSAIC);
	CHECK(c.mosaic.disp_x == 1920 - 200 - 100 && c.mosaic.disp_y == 1080 - 100 - 50);
	CHECK_EQ(c.mosaic.block_size, OSG_MOSAIC_BLK_32X32);
	CHECK_EQ(c.mosaic.fg_alpha, 3);
	m.mosaic_blk_sz = (struct osg_mosaic_blk_size_t){ 32, 16 };
	CHECK_EQ(osg_mask_cfg(&m, &t, &pal, &c), 0);
	CHECK_EQ(c.mosaic.block_size, OSG_MOSAIC_BLK_8X8);
	m.st_pos[2].pos_x = 50;		/* bottom-right left of top-left */
	CHECK_EQ(osg_mask_cfg(&m, &t, &pal, &c), -1);
}

static void test_graph_cfg(void)
{
	struct osg_graph_palette_table_t pal;
	struct osg_graph_colorkey_table_t ck;
	struct osg_window_info_t w;
	struct osg_target t = { OSG_DST_YUV420_MB, 1920, 1088, OSG_DRV_ROT_270, 0x09600000,
				0, 0, 1 };
	struct osg_rot_buf rb = { 0x09800000, 0x4000, 0 };
	struct osg_drv_job_cfg c;
	int i;

	for (i = 0; i < 16; i++) {
		pal.tbl[i] = (osg_color_argb_t){ 0xff, i, 2 * i, 3 * i };
		ck.tbl[i] = (osg_color_argb_t){ 0x80, 0x11 * i, 0x22, 0x33 };
	}
	memset(&w, 0, sizeof(w));
	w.enable = 1;
	w.osg_idx = 0;
	w.st_grap.type = OSG_SRC_2BIT_PALETTE;
	w.st_grap.width = 48;
	w.st_grap.height = 32;
	w.st_grap.pa_addr = 0x09700000;
	w.st_grap.source_img_ddr_id = 1;
	w.st_disp.pos_x = 16;
	w.st_disp.pos_y = 8;
	w.st_disp.fg_alpha = 7;
	w.st_disp.bg_alpha = 9;		/* clamped */
	w.st_disp.align_type = OSG_ALIGN_TOP_LEFT;
	w.colorkey.enable = 1;
	w.colorkey.ref_alpha = 1;
	w.colorkey.pal_sel = 5;
	CHECK_EQ(osg_graph_cfg(&w, &t, &pal, &ck, &rb, &c), 0);
	CHECK_EQ(c.op, OSG_DRV_GRAPH);
	CHECK_EQ(c.dst_img.ddr_id, 1);
	CHECK_EQ(c.graph.img_addr, 0x09700000);
	CHECK_EQ(c.graph.img_ddr_id, 1);
	CHECK_EQ(c.graph.src_fmt, OSG_SRC_2BIT_PALETTE);
	CHECK_EQ(c.graph.rot_mode, OSG_DRV_ROT_270);
	CHECK_EQ(c.graph.rot_addr, 0x09800000);
	/* 270: top-left becomes bottom-left with x/y swapped, 32 x 48 on the target */
	CHECK_EQ(c.graph.disp_x, 8);
	CHECK_EQ(c.graph.disp_y, 1088 - 48 - 16);
	CHECK_EQ(c.graph.fg_alpha, 7);
	CHECK_EQ(c.graph.bg_alpha, 7);
	CHECK_EQ(c.graph.color_key_en, 1);
	CHECK_EQ(c.graph.color_key_ref_alpha, 1);
	CHECK(c.graph.color_key.a == 0x80 && c.graph.color_key.r == 0x55 &&
	      c.graph.color_key.g == 0x22 && c.graph.color_key.b == 0x33);
	CHECK(c.graph.pal_tab[4].a == 0xff && c.graph.pal_tab[4].r == 4 &&
	      c.graph.pal_tab[4].g == 8 && c.graph.pal_tab[4].b == 12);
	/* no rotation buffer: a rotated window cannot be drawn */
	CHECK_EQ(osg_graph_cfg(&w, &t, &pal, &ck, NULL, &c), -1);
	/* raster target: rotation is ignored, placement is plain */
	t.fmt = OSG_DST_YUV420_SEM_P;
	w.st_disp.align_type = OSG_ALIGN_TOP_RIGHT;
	w.colorkey.enable = 0;
	w.st_grap.type = OSG_SRC_ARGB1555;
	CHECK_EQ(osg_graph_cfg(&w, &t, &pal, &ck, NULL, &c), 0);
	CHECK_EQ(c.graph.rot_mode, OSG_DRV_ROT_0);
	CHECK_EQ(c.graph.rot_addr, 0);
	CHECK_EQ(c.graph.disp_x, 1920 - 48 - 16);
	CHECK_EQ(c.graph.disp_y, 8);
	CHECK_EQ(c.graph.color_key_en, 0);
	CHECK_EQ(c.graph.pal_tab[4].a, 0);	/* not a palette format */
	w.st_grap.type = 9;			/* the vendor warns and takes ARGB1555 */
	CHECK_EQ(osg_graph_cfg(&w, &t, &pal, &ck, NULL, &c), 0);
	CHECK_EQ(c.graph.src_fmt, OSG_SRC_ARGB1555);
}

static void test_checks(void)
{
	struct osg_window_info_t w;
	struct osg_mask_mosaic_win_t m;

	memset(&w, 0, sizeof(w));
	CHECK(osg_graph_win_check(&w, 4) == NULL);	/* disabled: anything goes */
	w.enable = 1;
	w.osg_idx = 3;
	w.st_grap.width = 16;
	w.st_grap.height = 16;
	w.st_grap.pa_addr = 0x09700000;
	CHECK(osg_graph_win_check(&w, 4) == NULL);
	w.osg_idx = 4;
	CHECK(osg_graph_win_check(&w, 4) != NULL);
	w.osg_idx = 0;
	w.st_grap.pa_addr = 0;
	CHECK(osg_graph_win_check(&w, 4) != NULL);
	if (sizeof(w.st_grap.pa_addr) > 4) {	/* the engine's addresses are 32 bits */
		w.st_grap.pa_addr = (unsigned long)0x109700000ull;
		CHECK(osg_graph_win_check(&w, 4) != NULL);
	}
	w.st_grap.pa_addr = 1;
	w.colorkey.enable = 1;
	w.colorkey.pal_sel = 16;
	CHECK(osg_graph_win_check(&w, 4) != NULL);
	memset(&m, 0, sizeof(m));
	m.enable = 1;
	m.mask_idx = 2;
	CHECK(osg_mask_win_check(&m, 4) == NULL);
	m.pal_sel = 16;
	CHECK(osg_mask_win_check(&m, 4) != NULL);
	m.mosaic_en = 1;
	CHECK(osg_mask_win_check(&m, 4) == NULL);
	m.mask_idx = 4;
	CHECK(osg_mask_win_check(&m, 4) != NULL);
}

static void test_hwspec(void)
{
	KFLOW_OSG_HW_SPEC_INFO s;
	KFLOW_OSG_HW_SPEC_ROT r;

	memset(&s, 0, sizeof(s));
	s.op = OSG_OP_GRAPH;
	s.tar_type = OSG_BT_YUV420;
	CHECK(osg_hwspec_info(&s) == NULL);
	CHECK(s.tar_max_dim.w == 4096 && s.tar_max_dim.h == 4096);
	CHECK(s.tar_align_lv.w == 1 && s.tar_align_lv.h == 1);
	CHECK(s.src_align_lv.x == 2 && s.src_align_lv.y == 2 && s.src_align_lv.w == 4 &&
	      s.src_align_lv.h == 2);
	s.tar_type = OSG_BT_YUV422_SCE;
	CHECK(osg_hwspec_info(&s) == NULL);
	CHECK(s.tar_align_lv.w == 32 && s.src_align_lv.y == 1 && s.src_align_lv.h == 1);
	s.tar_type = OSG_BT_YUV420_MB;
	s.op = OSG_OP_MOSAIC;
	s.src_msc_sz = 8;
	s.src_y = 4;
	CHECK(osg_hwspec_info(&s) == NULL);
	CHECK_EQ(s.tar_align_lv.w, 16);
	CHECK_EQ(s.src_max_dim.w, 512);
	s.src_y = 8;
	CHECK(osg_hwspec_info(&s) == NULL);
	CHECK_EQ(s.src_max_dim.w, 4096);
	s.src_msc_sz = 32;
	CHECK(osg_hwspec_info(&s) == NULL);
	CHECK_EQ(s.src_max_dim.w, 2048);
	s.tar_type = OSG_BT_YUV420;
	s.src_msc_sz = 8;
	CHECK(osg_hwspec_info(&s) == NULL);
	CHECK_EQ(s.src_max_dim.w, 2048);
	s.src_msc_sz = 12;
	CHECK(osg_hwspec_info(&s) != NULL);
	s.op = 3;
	CHECK(osg_hwspec_info(&s) != NULL);

	r.op = OSG_OP_GRAPH;
	r.tar_type = OSG_BT_YUV422_MB;
	osg_hwspec_rot(&r);
	CHECK_EQ(r.src_rot_supt, 1);
	r.tar_type = OSG_BT_YUV420;
	osg_hwspec_rot(&r);
	CHECK_EQ(r.src_rot_supt, 0);
	r.op = OSG_OP_MASK;
	r.tar_type = OSG_BT_YUV422_MB;
	osg_hwspec_rot(&r);
	CHECK_EQ(r.src_rot_supt, 0);
}

static void test_fd(void)
{
	CHECK_EQ(osg_fd_ch(EM_FD(TYPE_OSG, 0, 0, 5), 1, 1, 64), 5);
	CHECK_EQ(osg_fd_ch(EM_FD(TYPE_OSG, 0, 1, 5), 1, 2, 64), 69);
	CHECK_EQ(osg_fd_ch(EM_FD(TYPE_OSG, 0, 0, 64), 1, 1, 64), -1);
	CHECK_EQ(osg_fd_ch(EM_FD(TYPE_VPE, 0, 0, 5), 1, 1, 64), -1);
	CHECK_EQ(osg_fd_ch(EM_FD(TYPE_OSG, 1, 0, 0), 1, 1, 64), -1);
}

/* a 32-bit caller's graphic window both ways */
static void test_window32(void)
{
	struct osg_window_info32_t c, b;
	struct osg_window_info_t w;

	memset(&c, 0, sizeof(c));
	c.enable = 1;
	c.osg_idx = 2;
	c.st_grap.width = 64;
	c.st_grap.pa_addr = 0x09700000;
	c.st_disp.pos_y = 30;
	c.colorkey.pal_sel = 5;
	osg_window_from32(&w, &c);
	CHECK(w.enable == 1 && w.osg_idx == 2 && w.st_grap.width == 64);
	CHECK(w.st_grap.pa_addr == 0x09700000 && w.st_disp.pos_y == 30);
	CHECK(w.colorkey.pal_sel == 5);
	osg_window_to32(&b, &w);
	CHECK(!memcmp(&b, &c, sizeof(b)));
}

int main(void)
{
	test_window32();
	test_parse();
	test_sizes();
	test_align();
	test_mask_cfg();
	test_graph_cfg();
	test_checks();
	test_hwspec();
	test_fd();
	TEST_DONE();
}
