/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kflow_osg's hardware-independent part: em job properties -> the
 * target picture, user windows -> engine job cfgs, placement (alignment
 * and rotation), the hardware-limit tables, window checks. Builds on the
 * host for tests/kflow_osg_test.c. Behaviour as worked out from the
 * NA51103 kflow_osg.ko (v3.0.3.000), see kflow_osg/README.md and
 * docs/osg.md.
 */
#ifndef KFLOW_OSG_FLOW_LOGIC_H
#define KFLOW_OSG_FLOW_LOGIC_H

#ifndef HOST_TEST
#include <linux/types.h>
#include <linux/string.h>
#endif
#include <kflow_common/em.h>
#include <kflow_videoosg/osg_ioctl.h>
#include <kdrv_videoosg/osg_drv_ctl.h>

/* em/vpd buffer types the OSG draws on (usr.h's VPD_BUFTYPE_*) */
#define OSG_BT_YUV420		0x10
#define OSG_BT_YUV420_SCE	0x11
#define OSG_BT_YUV420_MB	0x12
#define OSG_BT_YUV422		0x20
#define OSG_BT_YUV422_SCE	0x21
#define OSG_BT_YUV422_MB	0x22

#define OSG_PROP_SRC_FMT	0x001
#define OSG_PROP_SRC_BG_DIM	0x004
#define OSG_PROP_PARAM_1	0xd00	/* "osg_par_1"/"osg_param_1": [3:0] rotation */

/* buffer type -> engine target format; unknown types are taken as 4:2:2 packed */
static inline u32 osg_dstfmt(u32 buf_type, int *known)
{
	*known = 1;
	switch (buf_type) {
	case OSG_BT_YUV420:	return OSG_DST_YUV420_SEM_P;
	case OSG_BT_YUV420_SCE:	return OSG_DST_YUV420_SCE;
	case OSG_BT_YUV420_MB:	return OSG_DST_YUV420_MB;
	case OSG_BT_YUV422:	return OSG_DST_YUV422_PACK;
	case OSG_BT_YUV422_SCE:	return OSG_DST_YUV422_SCE;
	case OSG_BT_YUV422_MB:	return OSG_DST_YUV422_MB;
	}
	*known = 0;
	return OSG_DST_YUV422_PACK;
}

/* only macroblock targets take rotated graphics */
static inline int osg_rot_supported(u32 dst_fmt)
{
	return dst_fmt == OSG_DST_YUV422_MB || dst_fmt == OSG_DST_YUV420_MB;
}

/* 0..255 -> the engine's 8 alpha steps */
static inline u32 osg_alpha8(u32 a)
{
	if (a <= 32)
		return 0;
	if (a > 224)
		return 7;
	return (a - 1) / 32;
}

/*
 * Bytes a target picture needs. The vendor rounds the sizes down before
 * multiplying (lenient), and so does this; 64-bit, so nothing wraps.
 */
static inline unsigned long long osg_buf_size(u32 fmt, u32 w, u32 h)
{
	unsigned long long w8 = w & ~7u, w16 = w & ~15u, w32 = w >> 5;

	switch (fmt) {
	case OSG_DST_YUV422_PACK:	return w8 * (h & ~1u) * 2;
	case OSG_DST_YUV420_SEM_P:	return w16 * (h & ~1u) * 3 / 2;
	case OSG_DST_YUV422_MB:		return w16 * (h & ~15u) * 2;
	case OSG_DST_YUV420_MB:		return w16 * (h & ~15u) * 3 / 2;
	case OSG_DST_YUV422_SCE:	return w32 * (h & ~1u) * 48;
	case OSG_DST_YUV420_SCE:	return ((w32 * 3 + 1) / 2) * (h & ~1u) * 48 / 2;
	}
	return 0;
}

/* the engine's target width and height registers (TAR0/TAR2) are 13 bits */
#define OSG_TAR_DIM_MAX		8191

/* the picture a job draws on */
struct osg_target {
	u32 fmt;			/* enum osg_dst_img_fmt */
	u32 w, h;
	u32 rot;			/* enum osg_drv_rotate_mode */
	u32 pa, va, size, ddr_id;
};

/*
 * Read an em job's input properties (channel 0 only, up to the first id
 * 0) and its in_buf.buf[0] into t. NULL, or why the job cannot run.
 */
static inline const char *osg_parse_job(const struct video_properties_t *props,
					const struct video_buf_t *buf, struct osg_target *t)
{
	const struct video_property_t *p = props->p;
	int have_fmt = 0, known;
	u32 i;

	memset(t, 0, sizeof(*t));
	for (i = 0; p && i < props->max_p_num && p[i].id; i++) {
		if (p[i].pch)
			continue;
		switch (p[i].id) {
		case OSG_PROP_SRC_FMT:
			if (!have_fmt) {
				t->fmt = osg_dstfmt(p[i].value, &known);
				have_fmt = 1;
			}
			break;
		case OSG_PROP_SRC_BG_DIM:
			t->w = p[i].value >> 16;
			t->h = p[i].value & 0xffff;
			if (!t->w || !t->h)
				return "src_bg_dim is 0";
			break;
		case OSG_PROP_PARAM_1:
			t->rot = (p[i].value & 0xf) <= OSG_DRV_ROT_90 ? (p[i].value & 0xf) : 0;
			break;
		}
	}
	if (!t->w || !t->h)
		return "no src_bg_dim";
	if (t->w > OSG_TAR_DIM_MAX || t->h > OSG_TAR_DIM_MAX)
		return "src_bg_dim past the engine's target registers";
	t->pa = buf->addr_pa;
	t->va = buf->addr_va;
	t->size = buf->size;
	t->ddr_id = buf->ddr_id;
	if (!t->pa)
		return "no buffer";
	if (t->size < osg_buf_size(t->fmt, t->w, t->h) ||
	    (unsigned long long)t->pa + osg_buf_size(t->fmt, t->w, t->h) > 0x100000000ull)
		return "buffer smaller than the picture";
	return NULL;
}

struct osg_rect {
	u32 x, y, w, h;
};

/*
 * Place a w x h window aligned as align in a W x H picture; x, y are the
 * offsets from the aligned edge (ignored for centring). -1 if it does not fit.
 */
static inline int osg_align_rect(u32 W, u32 H, u32 align, const struct osg_rect *in,
				 struct osg_rect *out)
{
	*out = *in;
	if (align > OSG_ALIGN_CENTER)
		return -1;
	switch (align) {		/* x */
	case OSG_ALIGN_TOP_CENTER:
	case OSG_ALIGN_BOTTOM_CENTER:
	case OSG_ALIGN_CENTER:
		if (W < in->w)
			return -1;
		out->x = (W - in->w) / 2;
		break;
	case OSG_ALIGN_TOP_RIGHT:
	case OSG_ALIGN_BOTTOM_RIGHT:
		if (W < in->x + in->w)
			return -1;
		out->x = W - in->w - in->x;
		break;
	}
	switch (align) {		/* y */
	case OSG_ALIGN_BOTTOM_LEFT:
	case OSG_ALIGN_BOTTOM_CENTER:
	case OSG_ALIGN_BOTTOM_RIGHT:
		if (H < in->y + in->h)
			return -1;
		out->y = H - in->h - in->y;
		break;
	case OSG_ALIGN_CENTER:
		if (H < in->h)
			return -1;
		out->y = (H - in->h) / 2;
		break;
	}
	return 0;
}

/*
 * A rotated graphic: what the user's placement (align, x, y in the shown
 * orientation, w x h the unrotated graphic) becomes in the target's own
 * orientation, before osg_align_rect(). The window's w and h swap; corner
 * alignments move to the corner the rotation takes them to; edge-centred
 * ones become explicit positions. -1 if it does not fit.
 */
static inline int osg_rot_rect(u32 W, u32 H, u32 align, const struct osg_rect *in, u32 rot,
			       u32 *align_out, struct osg_rect *out)
{
	/* for 270 (index 0) and 90 (index 1): the corner alignment each one becomes */
	static const signed char corner[2][7] = {
		/* TL  TC  TR  BL  BC  BR  C */
		{ 3, -1, 0, 5, -1, 2, -1 },	/* 270 */
		{ 2, -1, 5, 0, -1, 3, -1 },	/* 90 */
	};
	int r, a;

	*out = *in;
	*align_out = align;
	if (rot != OSG_DRV_ROT_270 && rot != OSG_DRV_ROT_90)
		return 0;
	if (align > OSG_ALIGN_CENTER)
		return -1;
	r = rot == OSG_DRV_ROT_270 ? 0 : 1;
	out->w = in->h;
	out->h = in->w;
	a = corner[r][align];
	if (a >= 0) {
		*align_out = a;
		out->x = in->y;
		out->y = in->x;
		return 0;
	}
	*align_out = OSG_ALIGN_TOP_LEFT;
	if (H < in->w)
		return -1;
	out->y = (H - in->w) / 2;
	if (align == OSG_ALIGN_CENTER) {
		if (W < in->h)
			return -1;
		out->x = (W - in->h) / 2;
		return 0;
	}
	/* top/bottom centre: the edge they hug turns into the left or right one */
	if ((rot == OSG_DRV_ROT_270) == (align == OSG_ALIGN_TOP_CENTER)) {
		out->x = in->y;
		return 0;
	}
	if (W < in->h + in->y)
		return -1;
	out->x = W - in->h - in->y;
	return 0;
}

/* ---- windows -> engine jobs ---- */

static inline void osg_cfg_target(struct osg_drv_job_cfg *c, const struct osg_target *t)
{
	c->dst_img.addr = t->pa;
	OSG_SET_DDR_ID(c->dst_img.ddr_id, t->ddr_id);
	c->dst_img.w = t->w;
	c->dst_img.h = t->h;
	c->dst_img.fmt = t->fmt;
}

static inline u32 osg_mosaic_blk(u32 w, u32 h)
{
	if (w == 8 && h == 8)
		return OSG_MOSAIC_BLK_8X8;
	if (w == 16 && h == 16)
		return OSG_MOSAIC_BLK_16X16;
	if (w == 32 && h == 32)
		return OSG_MOSAIC_BLK_32X32;
	if (w == 64 && h == 64)
		return OSG_MOSAIC_BLK_64X64;
	return OSG_MOSAIC_BLK_8X8;	/* the vendor warns and takes 8x8 */
}

/* a mask or mosaic window: rectangle from its top-left and bottom-right corners */
static inline int osg_mask_cfg(const struct osg_mask_mosaic_win_t *m, const struct osg_target *t,
			       const struct osg_mask_palette_table_t *pal,
			       struct osg_drv_job_cfg *c)
{
	struct osg_rect in, r;

	memset(c, 0, sizeof(*c));
	if (m->st_pos[2].pos_x < m->st_pos[0].pos_x || m->st_pos[2].pos_y < m->st_pos[0].pos_y)
		return -1;
	in.x = m->st_pos[0].pos_x;
	in.y = m->st_pos[0].pos_y;
	in.w = m->st_pos[2].pos_x - in.x;
	in.h = m->st_pos[2].pos_y - in.y;
	if (osg_align_rect(t->w, t->h, m->align_type, &in, &r))
		return -1;
	osg_cfg_target(c, t);
	if (m->mosaic_en) {
		c->op = OSG_DRV_MOSAIC;
		c->mosaic.disp_x = r.x;
		c->mosaic.disp_y = r.y;
		c->mosaic.img_w = r.w;
		c->mosaic.img_h = r.h;
		c->mosaic.fg_alpha = osg_alpha8(m->alpha);
		c->mosaic.block_size = osg_mosaic_blk(m->mosaic_blk_sz.w, m->mosaic_blk_sz.h);
		return 0;
	}
	c->op = OSG_DRV_MASK;
	c->mask.disp_x = r.x;
	c->mask.disp_y = r.y;
	c->mask.img_w = r.w;
	c->mask.img_h = r.h;
	c->mask.hollow_en = m->line_hit_opt ? 1 : 0;
	c->mask.hollow_bd_size = m->mask_border_sz <= 3 ? m->mask_border_sz : 0;
	c->mask.y0 = pal->tbl[m->pal_sel & 15].y0;
	c->mask.y1 = pal->tbl[m->pal_sel & 15].y1;
	c->mask.cb = pal->tbl[m->pal_sel & 15].cb;
	c->mask.cr = pal->tbl[m->pal_sel & 15].cr;
	c->mask.fg_alpha = osg_alpha8(m->alpha);
	return 0;
}

struct osg_rot_buf {
	u32 pa, size, ddr_id;
};

static inline void osg_argb_to_pal(const osg_color_argb_t *in, struct osg_palette_info *out)
{
	out->a = in->a;
	out->r = in->r;
	out->g = in->g;
	out->b = in->b;
}

/* a graphic window */
static inline int osg_graph_cfg(const struct osg_window_info_t *w, const struct osg_target *t,
				const struct osg_graph_palette_table_t *pal,
				const struct osg_graph_colorkey_table_t *ckey,
				const struct osg_rot_buf *rb, struct osg_drv_job_cfg *c)
{
	struct osg_drv_graph_cfg *g = &c->graph;
	struct osg_rect in, rr, r;
	u32 align, i;

	memset(c, 0, sizeof(*c));
	c->op = OSG_DRV_GRAPH;
	osg_cfg_target(c, t);
	if ((u64)w->st_grap.pa_addr > 0xffffffffull)
		return -1;			/* the engine's addresses are 32 bits */
	g->img_addr = (u32)w->st_grap.pa_addr;
	OSG_SET_DDR_ID(g->img_ddr_id, w->st_grap.source_img_ddr_id);
	g->src_fmt = w->st_grap.type <= OSG_SRC_4BIT_PALETTE ? w->st_grap.type : 0;
	g->img_w = w->st_grap.width;
	g->img_h = w->st_grap.height;
	g->rot_mode = osg_rot_supported(t->fmt) ? t->rot : OSG_DRV_ROT_0;
	if (g->rot_mode != OSG_DRV_ROT_0 ||
	    (OSG_MB_GRAPH_NEEDS_WORK && osg_rot_supported(t->fmt))) {
		if (!rb || !rb->pa)
			return -1;	/* no rotation buffer (max_pattern_* too small) */
		g->rot_addr = rb->pa;
		g->rot_size = rb->size;
		OSG_SET_DDR_ID(g->rot_ddr_id, rb->ddr_id);
	}
	in.x = w->st_disp.pos_x;
	in.y = w->st_disp.pos_y;
	in.w = w->st_grap.width;
	in.h = w->st_grap.height;
	if (osg_rot_rect(t->w, t->h, w->st_disp.align_type, &in, g->rot_mode, &align, &rr))
		return -1;
	if (osg_align_rect(t->w, t->h, align, &rr, &r))
		return -1;
	g->disp_x = r.x;
	g->disp_y = r.y;
	g->fg_alpha = w->st_disp.fg_alpha <= 7 ? w->st_disp.fg_alpha : 7;
	g->bg_alpha = w->st_disp.bg_alpha <= 7 ? w->st_disp.bg_alpha : 7;
	g->color_key_en = w->colorkey.enable ? 1 : 0;
	if (g->color_key_en) {
		g->color_key_ref_alpha = w->colorkey.ref_alpha ? 1 : 0;
		osg_argb_to_pal(&ckey->tbl[w->colorkey.pal_sel & 15], &g->color_key);
	}
	if (g->src_fmt >= OSG_SRC_1BIT_PALETTE)
		for (i = 0; i < 16; i++)
			osg_argb_to_pal(&pal->tbl[i], &g->pal_tab[i]);
	return 0;
}

/* ---- window set checks (SET_MULTI_WINDOW / SET_MULTI_MASK) ---- */

/*
 * NA51068 (OSG_WIN_CHECK_CONTENT 0) stores whatever enabled windows it is
 * given: one past max_win is never drawn, one without a size or graphic
 * fails alone when drawn.
 */
#ifndef OSG_WIN_CHECK_CONTENT
#define OSG_WIN_CHECK_CONTENT	1
#endif

static inline const char *osg_graph_win_check(const struct osg_window_info_t *w, u32 max_win)
{
	if (w->enable != 1 || !OSG_WIN_CHECK_CONTENT)
		return NULL;
	if (w->osg_idx >= max_win)
		return "osg_idx >= max_win";
	if (!w->st_grap.width || !w->st_grap.height)
		return "graphic size 0";
	if (!w->st_grap.pa_addr)
		return "graphic address 0";
	if ((u64)w->st_grap.pa_addr > 0xffffffffull)
		return "graphic address past 4 GiB";	/* the engine's are 32 bits */
	if (w->colorkey.enable == 1 && w->colorkey.pal_sel > 15)
		return "colour key entry > 15";
	return NULL;
}

static inline const char *osg_mask_win_check(const struct osg_mask_mosaic_win_t *m, u32 max_win)
{
	if (m->enable != 1 || !OSG_WIN_CHECK_CONTENT)
		return NULL;
	if (m->mask_idx >= max_win)
		return "mask_idx >= max_win";
	if (!m->mosaic_en && m->pal_sel > 15)
		return "palette entry > 15";
	return NULL;
}

/* ---- hardware limits (IOCTL_OSG_GET_HW_SPEC_*) ---- */

#ifndef OSG_SPEC_KNOWN_TYPES	/* NA51068 refuses other buffer types (NA51103: 4:2:2) */
#define OSG_SPEC_KNOWN_TYPES	0
#endif

static inline const char *osg_hwspec_info(KFLOW_OSG_HW_SPEC_INFO *s)
{
	/* target: format, width and height alignment; 4096 x 4096 at most */
	static const u8 tar[6][3] = {
		{ OSG_DST_YUV422_PACK, 1, 1 }, { OSG_DST_YUV422_SCE, 32, 1 },
		{ OSG_DST_YUV422_MB, 16, 16 }, { OSG_DST_YUV420_SEM_P, 1, 1 },
		{ OSG_DST_YUV420_SCE, 32, 1 }, { OSG_DST_YUV420_MB, 16, 16 },
	};
	/* graphic and mask sources, by target format: x, y, w, h alignment */
	static const u8 src[6][5] = {
		{ OSG_DST_YUV422_PACK, 2, 1, 4, 1 }, { OSG_DST_YUV422_SCE, 2, 1, 4, 1 },
		{ OSG_DST_YUV422_MB, 2, 1, 4, 2 }, { OSG_DST_YUV420_SEM_P, 2, 2, 4, 2 },
		{ OSG_DST_YUV420_SCE, 2, 2, 4, 2 }, { OSG_DST_YUV420_MB, 2, 2, 4, 2 },
	};
	u32 fmt, i;
	int known;

	fmt = osg_dstfmt(s->tar_type, &known);
	if (OSG_SPEC_KNOWN_TYPES && !known)
		return "target type";
	for (i = 0; i < 6 && tar[i][0] != fmt; i++)
		;
	if (i == 6)
		return "target type";
	s->tar_max_dim.w = 4096;
	s->tar_max_dim.h = 4096;
	s->tar_align_lv.w = tar[i][1];
	s->tar_align_lv.h = tar[i][2];
	if (s->op > OSG_OP_MOSAIC)
		return "operation";
	for (i = 0; i < 6 && src[i][0] != fmt; i++)
		;
	s->src_align_lv.x = src[i][1];
	s->src_align_lv.y = src[i][2];
	s->src_align_lv.w = src[i][3];
	s->src_align_lv.h = src[i][4];
	s->src_max_dim.w = 4096;
	s->src_max_dim.h = 4096;
	if (s->op == OSG_OP_MOSAIC) {
		u32 blk;

		switch (s->src_msc_sz) {
		case 8:  blk = OSG_MOSAIC_BLK_8X8; break;
		case 16: blk = OSG_MOSAIC_BLK_16X16; break;
		case 32: blk = OSG_MOSAIC_BLK_32X32; break;
		case 64: blk = OSG_MOSAIC_BLK_64X64; break;
		default: return "mosaic block size";
		}
		/*
		 * The widest window per job: 8x8 blocks 2048 on raster and SCE
		 * targets; on MB targets 512 / 1024 / 2048 for 8 / 16 / 32
		 * pixel blocks, 4096 when the window's y is a multiple of an 8
		 * or 16 pixel block.
		 */
		if (osg_rot_supported(fmt)) {
			static const u16 mb_max[4] = { 512, 1024, 2048, 4096 };

			s->src_max_dim.w = mb_max[blk];
			if ((blk == OSG_MOSAIC_BLK_8X8 && !(s->src_y & 7)) ||
			    (blk == OSG_MOSAIC_BLK_16X16 && !(s->src_y & 15)))
				s->src_max_dim.w = 4096;
		} else if (blk == OSG_MOSAIC_BLK_8X8) {
			s->src_max_dim.w = 2048;
		}
	}
	return NULL;
}

static inline void osg_hwspec_rot(KFLOW_OSG_HW_SPEC_ROT *s)
{
	int known;

	s->src_rot_supt = s->op == OSG_OP_GRAPH ?
			  osg_rot_supported(osg_dstfmt(s->tar_type, &known)) : 0;
}

/* channel of an OSG fd: chip, engine, minor in that order */
static inline int osg_fd_ch(u32 fd, u32 chips, u32 engs, u32 minors)
{
	u32 chip = EM_FD_CHIP(fd), eng = EM_FD_ENGINE(fd), minor = EM_FD_MINOR(fd);

	if (EM_FD_TYPE(fd) != TYPE_OSG || chip >= chips || eng >= engs || minor >= minors)
		return -1;
	return (chip * engs + eng) * minors + minor;
}

/* ---- a 32-bit caller's graphic windows (AArch32 layout) ---- */

static inline void osg_window_from32(struct osg_window_info_t *w,
				     const struct osg_window_info32_t *c)
{
	memset(w, 0, sizeof(*w));
	w->enable = c->enable;
	w->osg_idx = c->osg_idx;
	w->st_grap.type = c->st_grap.type;
	w->st_grap.width = c->st_grap.width;
	w->st_grap.height = c->st_grap.height;
	w->st_grap.pa_addr = c->st_grap.pa_addr;
	w->st_grap.source_img_ddr_id = c->st_grap.source_img_ddr_id;
	w->st_disp = c->st_disp;
	w->colorkey = c->colorkey;
}

static inline void osg_window_to32(struct osg_window_info32_t *c,
				   const struct osg_window_info_t *w)
{
	memset(c, 0, sizeof(*c));
	c->enable = w->enable;
	c->osg_idx = w->osg_idx;
	c->st_grap.type = w->st_grap.type;
	c->st_grap.width = w->st_grap.width;
	c->st_grap.height = w->st_grap.height;
	c->st_grap.pa_addr = w->st_grap.pa_addr;	/* stored ones are below 4 GiB */
	c->st_grap.source_img_ddr_id = w->st_grap.source_img_ddr_id;
	c->st_disp = w->st_disp;
	c->colorkey = w->colorkey;
}

#endif /* KFLOW_OSG_FLOW_LOGIC_H */
