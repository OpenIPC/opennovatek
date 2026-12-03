/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51103 OSG engine: register map, job -> register programming and the
 * link-list command format, free of kernel dependencies so
 * tests/kdrv_osg_test.c can run it on the host. See docs/osg.md.
 *
 * Register names follow the NA51068 SDK's GPL osg_drv_reg_int.h (Novatek);
 * the offsets and fields used here were checked against the NA51103
 * kdrv_osg.ko (its osg_drv_eng_gen_* functions).
 */
#ifndef KDRV_OSG_LOGIC_H
#define KDRV_OSG_LOGIC_H

#ifndef HOST_TEST
#include <linux/types.h>
#include <linux/string.h>
#endif
#include <kdrv_videoosg/osg_drv_ctl.h>

/* ---- registers ---- */

#define OSG_GLB			0x000
#define   OSG_GLB_EN		(1u << 0)
#define   OSG_GLB_PROC_LL	(1u << 1)	/* PROC_MODE: link-list mode */
#define   OSG_GLB_KEY_ALPHA	(1u << 2)	/* colour key compares alpha too */
#define   OSG_GLB_FIRE		(1u << 3)	/* single job start */
#define   OSG_GLB_GRAPH_ROT	(1u << 4)	/* single job: rotation pass */
#define   OSG_GLB_GRAPH_DROP	(1u << 5)
#define   OSG_GLB_DISP_SHIFT	7		/* [8:7] enum osg_drv_op_mode */
#define   OSG_GLB_SCE		(1u << 11)	/* target is SCE (compressed) */
#define   OSG_GLB_IMG_420	(1u << 13)	/* IMG_TYPE: 4:2:0 target */
#define   OSG_GLB_ROT_SHIFT	14		/* [15:14] 0 raster, 1 MB, 2 MB 270, 3 MB 90 */
#define   OSG_GLB_DONE_SHIFT	16		/* [17:16] done interrupt: 1 per list, 2 per job */
#define   OSG_GLB_ERR_INT	(1u << 18)
#define   OSG_GLB_KEY_EN	(1u << 23)
#define   OSG_GLB_DMA_DIS	(1u << 24)
#define   OSG_GLB_GTYPE_SHIFT	26		/* [28:26] enum osg_src_img_fmt */
#define   OSG_GLB_SW_RESET	(1u << 31)
#define   OSG_GLB_FIELDS	((3u << 7) | OSG_GLB_SCE | OSG_GLB_IMG_420 | (3u << 14) | \
				 OSG_GLB_KEY_EN | (7u << 26) | OSG_GLB_KEY_ALPHA | \
				 OSG_GLB_GRAPH_DROP)
#define OSG_TAR0		0x00c	/* [12:0] height, [29:16] chroma line offset */
#define OSG_TAR1		0x010	/* target address, word aligned */
#define OSG_TAR2		0x014	/* [12:0] width, [29:16] line offset */
#define OSG_GRA0		0x018	/* graphic address, 8-byte aligned */
#define OSG_GRA1		0x01c	/* [12:0] width, [28:16] height (graphic or window) */
#define OSG_DSP0		0x020	/* [12:0] x, [28:16] y */
#define OSG_DSP1		0x024	/* [2:0] bg alpha, [6:4] fg alpha, 8 edge, 9 chroma swap,
					 * 16 hollow, [18:17] border, [21:20] mosaic block */
#define OSG_MSK			0x028	/* [7:0] cb, [15:8] y0, [23:16] cr, [31:24] y1 */
#define OSG_LL_ADDR		0x030	/* write the list address: starts it */
#define OSG_CST0		0x040	/* RGB -> YUV coefficients */
#define OSG_CST1		0x044
#define OSG_CST2		0x048
#define OSG_ROT			0x050	/* rotation work buffer, 8-byte aligned */
#define OSG_CKEY		0x060	/* [7:0] b, [15:8] g, [23:16] r, [31:24] a */
#define OSG_INTSTS		0x070	/* 0 done, 1 error, 2 terminated, 3 warning; write back */
#define   OSG_INT_DONE		(1u << 0)
#define   OSG_INT_ERRS		0xeu
#define OSG_VERSION		0x080
#define OSG_STATUS0		0x084	/* bit 0: idle (polled after DMA_DIS) */
#define OSG_BLEND_OPT		0x0ac	/* bit 8 graphic blend option */
#define OSG_LL_STAT0		0x100
#define OSG_PAL(n)		(0x300 + 4 * (n))	/* palette, OSG_CKEY's layout */
#define OSG_LL_ADDR_H		0x340	/* list address bits 35:32 */
#define OSG_ADDR_H		0x344	/* job address bits 35:32 (written 0) */
#define OSG_REG_SIZE		0x1000
#ifndef OSG_LL_END_TAG		/* the end command's [3:0]; NA51068's driver writes 0 */
#define OSG_LL_END_TAG(n)	(n)
#endif
#ifndef OSG_DISABLE_AT_REMOVE	/* NA51068's driver clears GLB EN when it goes */
#define OSG_DISABLE_AT_REMOVE	0
#endif
#ifndef OSG_HAS_ADDR_H		/* NA51068 (32-bit addresses) has no 0x340 / 0x344 */
#define OSG_HAS_ADDR_H		1
#endif

/* BT.601 RGB -> YCbCr coefficients written at probe */
#define OSG_CST0_VAL		0x000f4b26u
#define OSG_CST1_VAL		0x0041d5eau
#define OSG_CST2_VAL		0x00f5c941u

/* ---- link-list commands: 64 bits, low word first ---- */

#define OSG_LL_OP_SHIFT		28
#define OSG_LL_WRITE_HI(off)	(0x8000f000u | ((u32)(off) & 0xfffu))	/* all byte enables */
#define OSG_LL_FIRE_HI(rot)	(0x20000000u | ((u32)(rot) ? 0x10000000u : 0))
#define OSG_LL_END_LO(idx)	((u32)(idx) & 0xfu)

struct osg_ll_cmd {
	u32 lo, hi;
};

struct osg_reg_write {
	u32 off, val;
};

/* the most register writes one job segment takes (graph: 9 + 16 palette + 2) */
#define OSG_MAX_WRITES		28
/* ... and list commands: the writes plus two fires */
#define OSG_MAX_CMDS_PER_SEG	(OSG_MAX_WRITES + 2)

/* ---- format helpers (kdrv_osg's osg_uti_*) ---- */

static inline int osg_fmt_is_420(u32 fmt)
{
	return fmt == OSG_DST_YUV420_SEM_P || fmt == OSG_DST_YUV420_MB ||
	       fmt == OSG_DST_YUV420_SCE;
}

static inline int osg_fmt_is_mb(u32 fmt)
{
	return fmt == OSG_DST_YUV422_MB || fmt == OSG_DST_YUV420_MB;
}

static inline int osg_fmt_is_sce(u32 fmt)
{
	return fmt == OSG_DST_YUV422_SCE || fmt == OSG_DST_YUV420_SCE;
}

/* GLB ROT_MODE for a target format and graphic rotation; -1 if impossible */
static inline int osg_glb_rot_mode(u32 fmt, u32 rot)
{
	if (fmt >= OSG_DST_FMT_MAX)
		return -1;
	if (rot == OSG_DRV_ROT_0)
		return osg_fmt_is_mb(fmt) ? 1 : 0;
	if (!osg_fmt_is_mb(fmt))
		return -1;
	if (rot == OSG_DRV_ROT_270)
		return 2;
	if (rot == OSG_DRV_ROT_90)
		return 3;
	return -1;
}

/* line offset field: only a 4:2:0 SCE target whose width is not 64-aligned has one */
static inline u32 osg_lofs(u32 fmt, u32 w)
{
	return (fmt == OSG_DST_YUV420_SCE && (w & 63)) ? 2 : 0;
}

/* rotation work buffer: 16x16 blocks of 256 bytes x bits per pixel / 8 */
static inline u32 osg_rot_buf_size(u32 src_fmt, u32 w, u32 h)
{
	u32 blocks = ((w + 15) >> 4) * ((h + 15) >> 4);

	switch (src_fmt) {
	case OSG_SRC_ARGB1555:
	case OSG_SRC_2BIT_PALETTE:
		return blocks * 512;
	case OSG_SRC_ARGB8888:
	case OSG_SRC_4BIT_PALETTE:
		return blocks * 1024;
	case OSG_SRC_1BIT_PALETTE:
		return blocks * 256;
	}
	return 0;
}

/*
 * Widest mosaic strip the engine takes in one job (osg_drv_limit.h's
 * records): wider windows are drawn as several jobs side by side.
 */
static inline u32 osg_mosaic_max_w(u32 fmt, u32 blk, u32 y)
{
	if (blk == OSG_MOSAIC_BLK_8X8) {
		if (!osg_fmt_is_mb(fmt))
			return fmt <= OSG_DST_YUV420_SEM_P ? 2048 : 4096;
		return (y & 7) ? 512 : 4096;
	}
	if (blk == OSG_MOSAIC_BLK_16X16) {
		if (!osg_fmt_is_mb(fmt))
			return 4096;
		return (y & 15) ? 1024 : 4096;
	}
	if (blk == OSG_MOSAIC_BLK_32X32)
		return osg_fmt_is_mb(fmt) ? 2048 : 4096;
	return 4096;
}

/* ---- checks ---- */

#define OSG_MAX_DIM		4096
#define OSG_FIELD13		0x1fffu

/* the window (x, y, w, h) and alignment rules shared by the three operations */
static inline const char *osg_check_common(const struct osg_drv_dst_img *d, u32 x, u32 y,
					   u32 w, u32 h, u32 align_w)
{
	if (d->fmt >= OSG_DST_FMT_MAX)
		return "target format";
	if (!d->addr)
		return "target address";
	if (!d->w || !d->h || d->w > OSG_MAX_DIM || d->h > OSG_MAX_DIM)
		return "target size";
	if (osg_fmt_is_mb(d->fmt) && ((d->w & 15) || (d->h & 15)))
		return "MB target not 16-aligned";
	if (osg_fmt_is_sce(d->fmt) && (d->w & 31))
		return "SCE target width not 32-aligned";
	if (d->w & 3)
		return "target width not 4-aligned";
	if (d->h & 1)
		return "target height odd";
	if (!w || !h)
		return "window size";
	if (x & 1)
		return "x odd";
	if (osg_fmt_is_420(d->fmt) && (y & 1))
		return "y odd on a 4:2:0 target";
	if (w & (align_w - 1))
		return "window width alignment";
	if (osg_fmt_is_420(d->fmt) && (h & 1))
		return "window height odd on a 4:2:0 target";
	if (x + w > d->w || y + h > d->h)
		return "window outside the target";
	return NULL;
}

/* NULL if the engine can take cfg, else why not */
static inline const char *osg_cfg_check(const struct osg_drv_job_cfg *c)
{
	const struct osg_drv_dst_img *d = &c->dst_img;
	const char *why;

	switch (c->op) {
	case OSG_DRV_GRAPH: {
		const struct osg_drv_graph_cfg *g = &c->graph;
		u32 w = g->img_w, h = g->img_h;

		if (g->src_fmt >= OSG_SRC_FMT_MAX)
			return "graphic format";
		if (!g->img_addr)
			return "graphic address";
		if (osg_glb_rot_mode(d->fmt, g->rot_mode) < 0)
			return "rotation on this target";
		if (g->rot_mode != OSG_DRV_ROT_0) {
			if (!g->rot_addr ||
			    g->rot_size < osg_rot_buf_size(g->src_fmt, g->img_w, g->img_h))
				return "rotation buffer";
			if (h & 1)
				return "rotated graphic height odd";
			w = g->img_h;	/* the window on the target is the rotated one */
			h = g->img_w;
		}
		if (OSG_MB_GRAPH_NEEDS_WORK && osg_fmt_is_mb(d->fmt) && !g->rot_addr)
			return "MB target without a work buffer";
		if (g->fg_alpha > OSG_ALPHA_MAX || g->bg_alpha > OSG_ALPHA_MAX)
			return "alpha";
		why = osg_check_common(d, g->disp_x, g->disp_y, w, h,
				       g->rot_mode != OSG_DRV_ROT_0 ? 2 : 4);
		return why;
	}
	case OSG_DRV_MASK: {
		const struct osg_drv_mask_cfg *m = &c->mask;

		if (m->fg_alpha > OSG_ALPHA_MAX)
			return "alpha";
		if (m->hollow_bd_size >= OSG_HOLLOW_BD_MAX)
			return "border size";
		return osg_check_common(d, m->disp_x, m->disp_y, m->img_w, m->img_h, 4);
	}
	case OSG_DRV_MOSAIC: {
		const struct osg_drv_mosaic_cfg *m = &c->mosaic;

		if (m->fg_alpha > OSG_ALPHA_MAX)
			return "alpha";
		if (m->block_size >= OSG_MOSAIC_BLK_MAX)
			return "block size";
		return osg_check_common(d, m->disp_x, m->disp_y, m->img_w, m->img_h, 4);
	}
	}
	return "operation";
}

/* jobs (list segments) a cfg takes: mosaic windows wider than a strip take several */
static inline u32 osg_cfg_segments(const struct osg_drv_job_cfg *c)
{
	u32 max;

	if (c->op != OSG_DRV_MOSAIC)
		return 1;
	max = osg_mosaic_max_w(c->dst_img.fmt, c->mosaic.block_size, c->mosaic.disp_y);
	return (c->mosaic.img_w + max - 1) / max;
}

/* ---- programming ---- */

/*
 * GLB for a job: glb_base is the value the driver set up at probe (enable,
 * processing and interrupt modes), the job's fields go on top.
 */
static inline u32 osg_glb_value(u32 glb_base, u32 op, u32 dst_fmt, u32 rot, u32 src_fmt,
				int key_en, int key_alpha, int graphic_drop)
{
	u32 v = glb_base & ~(OSG_GLB_FIELDS | OSG_GLB_FIRE | OSG_GLB_GRAPH_ROT);
	int rm = osg_glb_rot_mode(dst_fmt, rot);

	if (rm < 0)
		rm = 0;
	v |= (op & 3) << OSG_GLB_DISP_SHIFT;
	if (osg_fmt_is_420(dst_fmt))
		v |= OSG_GLB_IMG_420;
	if (osg_fmt_is_sce(dst_fmt))
		v |= OSG_GLB_SCE;	/* SCE targets are raster: rm is 0 */
	v |= ((u32)rm & 3) << OSG_GLB_ROT_SHIFT;
	v |= (src_fmt & 7) << OSG_GLB_GTYPE_SHIFT;
	if (key_en)
		v |= OSG_GLB_KEY_EN;
	if (key_alpha)
		v |= OSG_GLB_KEY_ALPHA;
	if (graphic_drop)
		v |= OSG_GLB_GRAPH_DROP;
	return v;
}

static inline u32 osg_pack13(u32 lo, u32 hi)
{
	return (lo & OSG_FIELD13) | ((hi & OSG_FIELD13) << 16);
}

static inline u32 osg_pack_ofs(u32 lo, u32 ofs)
{
	return (lo & OSG_FIELD13) | ((ofs & 0x3fffu) << 16);
}

static inline u32 osg_pack_color(u8 b, u8 g, u8 r, u8 a)
{
	return (u32)b | ((u32)g << 8) | ((u32)r << 16) | ((u32)a << 24);
}

static inline u32 osg_dsp1(u32 bg, u32 fg, u32 hollow, u32 bd, u32 blk)
{
	return (bg & 7) | ((fg & 7) << 4) | ((hollow & 1) << 16) | ((bd & 3) << 17) |
	       ((blk & 3) << 20);
}

/*
 * The register writes of job segment seg of cfg (checked with
 * osg_cfg_check), in the vendor's order. *rot is set when the job needs
 * the rotation pass first. Returns the number of writes.
 */
static inline int osg_job_writes(const struct osg_drv_job_cfg *c, u32 seg, u32 glb_base,
				 int graphic_drop, struct osg_reg_write *w, int *rot)
{
	const struct osg_drv_dst_img *d = &c->dst_img;
	u32 lofs = osg_lofs(d->fmt, d->w);
	int n = 0, i;

#define OSG_W(o, v) do { w[n].off = (o); w[n].val = (v); n++; } while (0)
	*rot = 0;
	switch (c->op) {
	case OSG_DRV_GRAPH: {
		const struct osg_drv_graph_cfg *g = &c->graph;
		int pal = g->src_fmt >= OSG_SRC_1BIT_PALETTE && g->src_fmt <= OSG_SRC_4BIT_PALETTE;

		OSG_W(OSG_GLB, osg_glb_value(glb_base, OSG_DRV_GRAPH, d->fmt, g->rot_mode,
					     g->src_fmt, g->color_key_en,
					     g->color_key_ref_alpha, graphic_drop));
		OSG_W(OSG_TAR1, d->addr & ~3u);
		OSG_W(OSG_TAR0, osg_pack_ofs(d->h, lofs));
		OSG_W(OSG_TAR2, osg_pack_ofs(d->w, lofs));
		OSG_W(OSG_GRA0, g->img_addr & ~7u);
		OSG_W(OSG_GRA1, osg_pack13(g->img_w, g->img_h));
		OSG_W(OSG_DSP0, osg_pack13(g->disp_x, g->disp_y));
		OSG_W(OSG_DSP1, osg_dsp1(g->bg_alpha, g->fg_alpha, 0, 0, 0));
		if (g->color_key_en)
			OSG_W(OSG_CKEY, osg_pack_color(g->color_key.b, g->color_key.g,
						       g->color_key.r, g->color_key.a));
		if (pal)
			for (i = 0; i < 16; i++)
				OSG_W(OSG_PAL(i), osg_pack_color(g->pal_tab[i].b, g->pal_tab[i].g,
								 g->pal_tab[i].r, g->pal_tab[i].a));
		if (OSG_HAS_ADDR_H)
			OSG_W(OSG_ADDR_H, 0);
		if (g->rot_mode != OSG_DRV_ROT_0 ||
		    (OSG_MB_GRAPH_NEEDS_WORK && osg_fmt_is_mb(d->fmt))) {
			OSG_W(OSG_ROT, g->rot_addr & ~7u);
			*rot = 1;
		}
		break;
	}
	case OSG_DRV_MASK: {
		const struct osg_drv_mask_cfg *m = &c->mask;

		OSG_W(OSG_GLB, osg_glb_value(glb_base, OSG_DRV_MASK, d->fmt, 0, 0, 0, 0,
					     graphic_drop));
		OSG_W(OSG_TAR1, d->addr & ~3u);
		OSG_W(OSG_TAR0, osg_pack_ofs(d->h, lofs));
		OSG_W(OSG_TAR2, osg_pack_ofs(d->w, lofs));
		OSG_W(OSG_GRA1, osg_pack13(m->img_w, m->img_h));
		OSG_W(OSG_DSP0, osg_pack13(m->disp_x, m->disp_y));
		OSG_W(OSG_MSK, (u32)m->cb | ((u32)m->y0 << 8) | ((u32)m->cr << 16) |
			       ((u32)m->y1 << 24));
		OSG_W(OSG_DSP1, osg_dsp1(0, m->fg_alpha, m->hollow_en ? 1 : 0,
					 m->hollow_bd_size, 0));
		if (OSG_HAS_ADDR_H)
			OSG_W(OSG_ADDR_H, 0);
		break;
	}
	case OSG_DRV_MOSAIC: {
		const struct osg_drv_mosaic_cfg *m = &c->mosaic;
		u32 max = osg_mosaic_max_w(d->fmt, m->block_size, m->disp_y);
		u32 x = m->disp_x + seg * max;
		u32 sw = m->img_w - seg * max;

		if (sw > max)
			sw = max;
		OSG_W(OSG_GLB, osg_glb_value(glb_base, OSG_DRV_MOSAIC, d->fmt, 0, 0, 0, 0,
					     graphic_drop));
		OSG_W(OSG_TAR0, osg_pack_ofs(d->h, lofs));
		OSG_W(OSG_TAR1, d->addr & ~3u);
		OSG_W(OSG_TAR2, osg_pack_ofs(d->w, lofs));
		OSG_W(OSG_GRA1, osg_pack13(sw, m->img_h));
		OSG_W(OSG_DSP0, osg_pack13(x, m->disp_y));
		OSG_W(OSG_DSP1, osg_dsp1(0, m->fg_alpha, 0, 0, m->block_size));
		if (OSG_HAS_ADDR_H)
			OSG_W(OSG_ADDR_H, 0);
		break;
	}
	}
#undef OSG_W
	return n;
}

/*
 * Append job segment seg of cfg to a list at cmd[0..]: its writes, then
 * the fire command (a rotation fire first when needed). Returns the
 * number of commands.
 */
static inline int osg_ll_job(const struct osg_drv_job_cfg *c, u32 seg, u32 glb_base,
			     int graphic_drop, struct osg_ll_cmd *cmd)
{
	struct osg_reg_write w[OSG_MAX_WRITES];
	int rot, n, i, k = 0;

	n = osg_job_writes(c, seg, glb_base, graphic_drop, w, &rot);
	for (i = 0; i < n; i++) {
		cmd[k].lo = w[i].val;
		cmd[k].hi = OSG_LL_WRITE_HI(w[i].off);
		k++;
	}
	if (rot) {
		cmd[k].lo = 0;
		cmd[k].hi = OSG_LL_FIRE_HI(1);
		k++;
	}
	cmd[k].lo = 0;
	cmd[k].hi = OSG_LL_FIRE_HI(0);
	k++;
	return k;
}

static inline void osg_ll_end(struct osg_ll_cmd *cmd, u32 tab_idx)
{
	cmd->lo = OSG_LL_END_LO(tab_idx);
	cmd->hi = 0;
}

/* GLB at probe: enable, list or single mode, interrupt modes */
static inline u32 osg_glb_init(int ll_mode, u32 int_mode)
{
	if (ll_mode)
		return OSG_GLB_EN | OSG_GLB_PROC_LL | ((int_mode & 3) << OSG_GLB_DONE_SHIFT) |
		       OSG_GLB_ERR_INT;
	return OSG_GLB_EN | (2u << OSG_GLB_DONE_SHIFT) | OSG_GLB_ERR_INT;
}

#endif /* KDRV_OSG_LOGIC_H */
