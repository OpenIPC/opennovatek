/* SPDX-License-Identifier: GPL-2.0 */
/*
 * AGE register map, job checks, the per-format and colour-conversion
 * tables and link-list encoding, free of kernel dependencies so
 * tests/kdrv_age_test.c can run them on the host. Registers, tables and
 * sequences: docs/gfx2d.md, "AGE".
 *
 * No SDK has an AGE header. Offsets and bits are from NA51103's
 * kdrv_age.ko (age_eng_*); the per-format words, the colour matrices
 * and the blend table were recorded from the vendor modules' link lists
 * (tools/gfx_probe on the stock 4.19 kernel in qemu-bench, nvt-engine
 * trace=on) and are reproduced here as data: for every job of that probe
 * the vendor's modules ran, age_program() writes the same registers with
 * the same values (tests/kdrv_age_test.c checks a set of them).
 */
#ifndef KDRV_AGE_LOGIC_H
#define KDRV_AGE_LOGIC_H

#ifndef HOST_TEST
#include <linux/string.h>
#include <linux/types.h>
#endif
#include <kdrv_gfx2d/kdrv_age.h>

/* ---- registers ---- */
#define AGE_CTRL		0x000	/* bit 0 start (single job; the list writes it too) */
#define   AGE_CTRL_START	(1u << 0)
#define   AGE_CTRL_RESET_BITS	0xe8000000u	/* set by the soft reset */
#define AGE_STS			0x004	/* single mode: [0] src1 busy, [4] src2 busy, [9] busy */
#define AGE_SRC1_FMT0		0x018	/* source 1 unpack: planes / channel layout */
#define AGE_SRC1_FMT1		0x01c	/*   bits per channel */
#define AGE_SRC1_FMT2		0x020	/*   alpha handling; [31:24], [23:16] the 1-bit alpha's values */
#define AGE_SRC1_CSC		0x024	/* 3 rows of 3 10-bit coefficients, then signs/offsets, more offsets */
#define AGE_SRC1_ADDR0		0x038	/* 0x03c, 0x040: planes 1, 2 */
#define AGE_SRC2_ADDR0		0x044	/* 0x048, 0x04c */
#define AGE_LOFS_A		0x054	/* [15:0] src1 plane 0, [31:16] src1 plane 1 */
#define AGE_LOFS_B		0x058	/* [15:0] src1 plane 2, [31:16] src2 plane 0 */
#define AGE_LOFS_C		0x05c	/* [15:0] src2 plane 1, [31:16] src2 plane 2 */
#define AGE_SRC2_FMT0		0x060	/* source 2 unpack, as 0x018..0x020 (0 with no picture) */
#define AGE_SRC2_CSC		0x06c	/* as 0x024..0x034 */
#define AGE_FLOW		0x080
#define   AGE_FLOW_ROT		(1u << 0)	/* with bit 21: source 1 through flip/rotate */
#define   AGE_FLOW_FRE(x)	(((x) & 7) << 16)	/* rotation, enum age_rot */
#define   AGE_FLOW_PASS		(1u << 19)	/* source 1 copied as it is */
#define   AGE_FLOW_SRC2_EN	(1u << 20)	/* source 2 a picture */
#define   AGE_FLOW_ROT_EN	(1u << 21)
#define AGE_SRC_SIZE		0x0a4	/* [15:0] width - 1, [31:16] height - 1 */
#define AGE_DST_SIZE		0x0a8	/* the same (also when rotating) */
#define AGE_PATGEN		0x0c0	/* [2] pattern generator replaces source 2's picture */
#define   AGE_PATGEN_EN		(1u << 2)
#define AGE_PAT_BOUND		0x0d0	/* pattern: 0xffffffff; ..0x0f0 gradient (0) */
#define AGE_PAT_COLOR		0x0e0	/* the colour's bytes, most significant first */
#define AGE_DMA_SRC		0x0f8	/* 0 (written unless the job is a pattern alone) */
#define AGE_DMA_DST		0x0fc	/* [14:12] interrupt enables */
#define   AGE_INT_LL		0x1000u	/* list mode */
#define   AGE_INT_SINGLE	0x3000u
#define AGE_BLEND_CTRL		0x100	/* [1:0] mode (2 without blending) and option bits */
#define AGE_BLEND_TYPE		0x104	/* Porter-Duff factors */
#define AGE_BLEND_ALPHA		0x108
#define AGE_BLEND_KEY		0x10c
#define AGE_BLEND_CONST		0x110
#define AGE_BLEND_EXT		0x114
#define AGE_DITHER		0x11c	/* [1:0] */
#define AGE_OUT_CSC		0x120	/* 3 rows, signs/offsets, offsets */
#define AGE_OUT_FMT0		0x134	/* output pack: 0x134..0x140 */
#define AGE_OUT_EN		0x13c	/* includes [2:0] output planes */
#define AGE_DST_ADDR0		0x14c	/* 0x150, 0x154 */
#define AGE_LOFS_D		0x158	/* [15:0] dst plane 0, [31:16] dst plane 1 */
#define AGE_LOFS_E		0x15c	/* [15:0] dst plane 2 */
#define AGE_LOFS_F		0x160
#define AGE_RESET		0x400	/* [31] reset */
#define AGE_LL_STS		0x404	/* list mode: [0] still busy, [1] op code error (not written back) */
#define   AGE_LL_BUSY		(1u << 0)
#define   AGE_LL_OPERR		(1u << 1)
#define AGE_LL_MODE		0x410	/* reads 1 after a list ran */
#define AGE_LL_ADDR		0x418
#define AGE_LL_FIRE		0x41c	/* 0x1000, then 0x30101 */
#define   AGE_LL_FIRE_PREP	0x1000u
#define   AGE_LL_FIRE_GO	0x30101u
#define AGE_LL_ADDR_HI		0x420
#define AGE_REG_SIZE		0x424

/* ---- link list: 64-bit commands, hi[31:24] the operation ---- */
#define AGE_LL_WRITE_HI(off)	(0x01000000u | (((off) & 0x3ffffu) >> 2))	/* lo: value */
#define AGE_LL_WAIT_HI		0x07010001u	/* lo: the event, 0x200 (engine idle) */
#define AGE_LL_WAIT_IDLE	0x200u
#define AGE_LL_NEXT_HI		0x06010000u	/* lo: address of the next command */

#define AGE_MAX_SIZE		0x7fff

/*
 * A format: planes and bytes per pixel, colour class, the order of its
 * three colour channels as the engine unpacks them (canonical index of
 * each raw channel: R G B = 0 1 2, Y U V = 0 1 2), the unpack words
 * (0x018..0x020, or 0x060..0x068 for source 2) and the pack words
 * (0x134..0x140). src / dst: whether the vendor takes it there.
 */
struct age_fmt_info {
	uint32_t fmt;
	uint8_t planes;
	uint8_t bpp[3];
	uint8_t w_align, h_align;
	uint8_t rgb;
	uint8_t raw[3];
	uint8_t alpha1;		/* 1-bit alpha: source 1's alpha[] go to 0x020 */
	uint8_t src1, dst;
	uint32_t unpack[3];
	uint32_t pack[4];
};

static const struct age_fmt_info age_fmt_tab[] = {
	{ AGE_FMT_ARGB8888, 1, { 4 }, 1, 1, 1, { 0, 1, 2 }, 0, 1, 1,
	  { 0x30000301, 0x77770000, 0x000000ff }, { 0x00000000, 0x81018, 0x301, 0 } },
	{ AGE_FMT_ARGB1555, 1, { 2 }, 1, 1, 1, { 0, 1, 2 }, 1, 1, 1,
	  { 0x10000301, 0x04440a00, 0x000040ff }, { 0x00033370, 0x50a0f, 0x101, 0 } },
	{ AGE_FMT_RGBA5551, 1, { 2 }, 1, 1, 1, { 0, 1, 2 }, 1, 1, 1,
	  { 0x10000301, 0x04440a00, 0x000043ff }, { 0x00073333, 0x1060b, 0x101, 0 } },
	{ AGE_FMT_BGR888, 1, { 3 }, 1, 1, 1, { 0, 1, 2 }, 0, 1, 1,
	  { 0x20000301, 0x07770f00, 0x00ff20ff }, { 0xff100000, 0x81018, 0x201, 0 } },
	{ AGE_FMT_RGB888, 1, { 3 }, 1, 1, 1, { 2, 1, 0 }, 0, 1, 1,
	  { 0x20000301, 0x07770f00, 0x00ff20ff }, { 0xff100000, 0x81018, 0x201, 0 } },
	{ AGE_FMT_R_G_B, 3, { 1, 1, 1 }, 1, 1, 1, { 2, 1, 0 }, 0, 0, 1,
	  { 0x01211107, 0x07770900, 0x00ff20ff }, { 0xff100000, 0x81018, 0x2100007, 0x21 } },
	{ AGE_FMT_YUV444, 1, { 3 }, 1, 1, 0, { 2, 1, 0 }, 0, 1, 1,
	  { 0x20000301, 0x07770f00, 0x00ff20ff }, { 0xff100000, 0x81018, 0x201, 0 } },
	{ AGE_FMT_YUV_A, 2, { 3, 1 }, 1, 1, 0, { 2, 1, 0 }, 0, 1, 1,
	  { 0x20012203, 0x77770300, 0x000000ff }, { 0x00000000, 0x81018, 0x100203, 1 } },
	{ AGE_FMT_Y_UV_420, 2, { 1, 1 }, 2, 2, 0, { 2, 1, 0 }, 0, 1, 1,
	  { 0x00012233, 0x07770d01, 0x00ff20ff }, { 0xff100000, 0x81018, 0x101003, 0x3001 } },
	{ AGE_FMT_Y_VU_420, 2, { 1, 1 }, 2, 2, 0, { 1, 2, 0 }, 0, 1, 1,
	  { 0x00012233, 0x07770d01, 0x00ff20ff }, { 0xff100000, 0x81018, 0x101003, 0x3001 } },
	{ AGE_FMT_Y8, 1, { 1 }, 1, 1, 0, { 0, 1, 2 }, 0, 1, 1,
	  { 0x00000301, 0x00070500, 0x00ff20ff }, { 0xff100000, 0x80808, 0x1, 0 } },
	{ AGE_FMT_UYVY, 1, { 2 }, 2, 1, 0, { 0, 1, 2 }, 0, 1, 0,
	  { 0x10000311, 0x077700c0, 0x00ff20ff }, { 0 } },
};

static inline const struct age_fmt_info *age_fmt_get(uint32_t fmt)
{
	unsigned int i;

	for (i = 0; i < sizeof(age_fmt_tab) / sizeof(age_fmt_tab[0]); i++)
		if (age_fmt_tab[i].fmt == fmt)
			return &age_fmt_tab[i];
	return NULL;
}

/*
 * Colour matrices, 10-bit magnitudes in 1/256, by the destination's type
 * (0 full range, 1 BT.601, 2 BT.709). YUV -> RGB: rows R, G, B, columns
 * Y, U, V; G's U and V are negative. RGB -> YUV: rows Y, U, V, columns R,
 * G, B; U's R and G, V's G and B are negative. The other words of each
 * block (offsets) are per type too.
 */
static const uint16_t age_y2r[3][3][3] = {
	{ { 0x100, 0x000, 0x167 }, { 0x100, 0x058, 0x0b7 }, { 0x100, 0x1c6, 0x000 } },
	{ { 0x12a, 0x000, 0x199 }, { 0x12a, 0x064, 0x0d0 }, { 0x12a, 0x204, 0x000 } },
	{ { 0x12a, 0x000, 0x1cc }, { 0x12a, 0x037, 0x089 }, { 0x12a, 0x21d, 0x000 } },
};
static const uint32_t age_y2r_off[3][2] = {
	{ 0x59ba1400, 0x716843bb }, { 0x709e1400, 0x8b94429f }, { 0x7c521400, 0x907f2685 },
};
static const uint16_t age_r2y[3][3][3] = {
	{ { 0x04d, 0x096, 0x01d }, { 0x02b, 0x055, 0x080 }, { 0x080, 0x06b, 0x015 } },
	{ { 0x042, 0x081, 0x019 }, { 0x026, 0x04a, 0x070 }, { 0x070, 0x05e, 0x012 } },
	{ { 0x02f, 0x09d, 0x010 }, { 0x01a, 0x057, 0x070 }, { 0x070, 0x066, 0x00a } },
};
static const uint32_t age_r2y_off[3][2] = {
	{ 0x40000000, 0x00004000 }, { 0x40000000, 0x08004000 }, { 0x40000000, 0x08004000 },
};

/* Porter-Duff factors (0x104) by blend type: none, clear, src, src_over, ..., xor, dst */
static const uint32_t age_blend_tab[14] = {
	0x45002300, 0x00000000, 0x10001000, 0x15001300, 0x71005100, 0x60004000, 0x04000200,
	0x70005000, 0x05000300, 0x65004300, 0x74005200, 0x11001100, 0x75005300, 0x01000100,
};

static inline uint32_t age_csc_word(uint32_t c0, uint32_t c1, uint32_t c2)
{
	return (c0 & 0x3ff) | ((c1 & 0x3ff) << 10) | ((c2 & 0x3ff) << 20);
}

/*
 * Input block (0x024 / 0x06c, 5 words): canonical channel k from the raw
 * channels (a permutation), or YUV -> RGB with the matrix's columns in
 * raw order; sign bit 3 * row + raw column for a negative coefficient.
 */
static inline void age_in_csc(const struct age_fmt_info *f, int conv, uint32_t t, uint32_t *w)
{
	unsigned int r, j;
	uint32_t c[3], sign = 0;

	for (r = 0; r < 3; r++) {
		for (j = 0; j < 3; j++) {
			if (conv) {
				c[j] = age_y2r[t][r][f->raw[j]];
				if (r == 1 && f->raw[j] != 0)
					sign |= 1u << (3 * r + j);
			} else {
				c[j] = f->raw[j] == r ? 0x100 : 0;
			}
		}
		w[r] = age_csc_word(c[0], c[1], c[2]);
	}
	w[3] = conv ? age_y2r_off[t][0] | sign : 0;
	w[4] = conv ? age_y2r_off[t][1] : 0;
}

/*
 * Output block (0x120, 5 words): raw output channel i from the canonical
 * channels, or RGB -> YUV with the matrix's rows in raw order. y8sel: the
 * vendor's RGB source to Y8, every row channel 2.
 */
static inline void age_out_csc(const struct age_fmt_info *f, int conv, int y8sel, uint32_t t,
			       uint32_t *w)
{
	unsigned int i, k;
	uint32_t c[3], sign = 0;

	for (i = 0; i < 3; i++) {
		for (k = 0; k < 3; k++) {
			if (y8sel) {
				c[k] = k == 2 ? 0x100 : 0;
			} else if (conv) {
				c[k] = age_r2y[t][f->raw[i]][k];
				if ((f->raw[i] == 1 && k < 2) || (f->raw[i] == 2 && k > 0))
					sign |= 1u << (3 * i + k);
			} else {
				c[k] = f->raw[i] == k ? 0x100 : 0;
			}
		}
		w[i] = age_csc_word(c[0], c[1], c[2]);
	}
	w[3] = conv ? age_r2y_off[t][0] | sign : 0;
	w[4] = conv ? age_r2y_off[t][1] : 0;
}

/* planes, addresses and line offsets of a picture */
static inline int age_check_pic(const struct age_fmt_info *f, const uint32_t *addr,
				const uint16_t *lofs, uint32_t w, uint32_t h)
{
	unsigned int p;

	if (!f || !w || !h || w > AGE_MAX_SIZE || h > AGE_MAX_SIZE ||
	    (w % f->w_align) || (h % f->h_align))
		return -1;
	for (p = 0; p < f->planes; p++)
		if (!addr[p] || lofs[p] < w * f->bpp[p])
			return -1;
	return 0;
}

/* source 1 rotated by 90 or 270 degrees: the output is h x w */
static inline int age_swaps(const struct age_job_cfg *c)
{
	return c->src1.en && c->src1.op == AGE_OP_FLIP_ROT && (c->src1.mode & 1);
}

/* size of what is processed: source 1's, else source 2's */
static inline void age_src_size(const struct age_job_cfg *c, uint32_t *w, uint32_t *h)
{
	*w = c->src1.en ? c->src1.width : c->src2.width;
	*h = c->src1.en ? c->src1.height : c->src2.height;
}

/*
 * Check a configuration: at least one source; sizes up to 0x7fff; sources
 * of the same size; planes with addresses and line offsets wide enough;
 * and what the vendor modules refused in the probe: R_G_B as source 1,
 * UYVY as destination, dithering, gradient patterns. 0 or -1.
 */
static inline int age_check_cfg(const struct age_job_cfg *c)
{
	const struct age_fmt_info *fd = age_fmt_get(c->dst.fmt), *f;
	uint32_t w, h;

	if (!c->src1.en && !c->src2.en)
		return -1;
	if (!fd || !fd->dst || c->dst.dith_en || c->dst.type > 2)
		return -1;
	if (c->src1.en) {
		f = age_fmt_get(c->src1.fmt);
		if (!f || !f->src1 || c->src1.op > AGE_OP_FLIP_ROT ||
		    (c->src1.op == AGE_OP_FLIP_ROT && c->src1.mode >= AGE_ROT_MAX))
			return -1;
		if (age_check_pic(f, c->src1.addr, c->src1.lofs, c->src1.width, c->src1.height))
			return -1;
	}
	if (c->src2.en) {
		if (c->src2.pat_en) {
			if (c->src2.mode != 0 || !c->src2.width || !c->src2.height ||
			    c->src2.width > AGE_MAX_SIZE || c->src2.height > AGE_MAX_SIZE)
				return -1;
		} else if (age_check_pic(age_fmt_get(c->src2.fmt), c->src2.addr, c->src2.lofs,
					 c->src2.width, c->src2.height)) {
			return -1;
		}
		if (c->src1.en) {
			w = age_swaps(c) ? c->src1.height : c->src1.width;
			h = age_swaps(c) ? c->src1.width : c->src1.height;
			if (w != c->src2.width || h != c->src2.height)
				return -1;
		}
	}
	if (c->blend.en && (c->blend.mode > 3 || c->blend.type > 13))
		return -1;
	age_src_size(c, &w, &h);
	return age_check_pic(fd, c->dst.addr, c->dst.lofs, age_swaps(c) ? h : w,
			     age_swaps(c) ? w : h);
}

/* ---- the register image ---- */
#define AGE_IMG_WORDS		(0x164 / 4)

struct age_img {
	uint32_t v[AGE_IMG_WORDS];
	uint8_t set[AGE_IMG_WORDS];
};

static inline void age_set(struct age_img *im, uint32_t off, uint32_t val)
{
	im->v[off / 4] = val;
	im->set[off / 4] = 1;
}

/*
 * The registers of a checked configuration, as the vendor's modules
 * program them in list mode, into im (written in register order).
 */
static inline void age_program(const struct age_job_cfg *c, struct age_img *im)
{
	const struct age_fmt_info *fd = age_fmt_get(c->dst.fmt);
	const struct age_fmt_info *f1 = c->src1.en ? age_fmt_get(c->src1.fmt) : NULL;
	const struct age_fmt_info *f2;
	int pic2 = c->src2.en && !c->src2.pat_en, pat = c->src2.en && c->src2.pat_en;
	/* the class the output stage sees: source 1's, else RGB (a pattern, source 2) */
	int src_rgb = f1 ? f1->rgb : 1, y8sel;
	uint32_t t = c->dst.type, csc[5], sw, sh, flow = 0, v, p, i, o;
	const uint8_t *b = (const uint8_t *)&c->blend;

	memset(im, 0, sizeof(*im));
	age_src_size(c, &sw, &sh);
	if (f1) {
		age_set(im, AGE_SRC1_FMT0, f1->unpack[0]);
		age_set(im, AGE_SRC1_FMT1, f1->unpack[1]);
		v = f1->unpack[2];
		if (f1->alpha1)
			v |= ((uint32_t)c->src1.alpha[0] << 24) | ((uint32_t)c->src1.alpha[1] << 16);
		age_set(im, AGE_SRC1_FMT2, v);
		age_in_csc(f1, !f1->rgb && fd->rgb, t, csc);
		for (i = 0; i < 5; i++)
			age_set(im, AGE_SRC1_CSC + 4 * i, csc[i]);
		for (p = 0; p < 3; p++)
			age_set(im, AGE_SRC1_ADDR0 + 4 * p, p < f1->planes ? c->src1.addr[p] : 0);
		age_set(im, AGE_LOFS_A, c->src1.lofs[0] |
			((f1->planes > 1 ? (uint32_t)c->src1.lofs[1] : 0) << 16));
	}
	if (f1 || pic2)
		age_set(im, AGE_LOFS_B, (f1 && f1->planes > 2 ? c->src1.lofs[2] : 0) |
			((pic2 ? (uint32_t)c->src2.lofs[0] : 0) << 16));
	if (pic2) {
		f2 = age_fmt_get(c->src2.fmt);
		for (p = 0; p < 3; p++)
			age_set(im, AGE_SRC2_ADDR0 + 4 * p, p < f2->planes ? c->src2.addr[p] : 0);
		age_set(im, AGE_LOFS_C, (f2->planes > 1 ? c->src2.lofs[1] : 0) |
			((f2->planes > 2 ? (uint32_t)c->src2.lofs[2] : 0) << 16));
		for (i = 0; i < 3; i++)
			age_set(im, AGE_SRC2_FMT0 + 4 * i, f2->unpack[i]);
		/*
		 * Source 2 joins source 1 in source 1's colours: a YUV picture
		 * under an RGB source 1 (hd_gfx_copy blending ARGB onto a YUV
		 * frame) goes through YUV -> RGB of the destination's type, as
		 * the vendor's; same-class pictures and source 2 alone pass as
		 * they are.
		 */
		age_in_csc(f2, f1 && (f1->rgb || fd->rgb) && !f2->rgb, t, csc);
		for (i = 0; i < 5; i++)
			age_set(im, AGE_SRC2_CSC + 4 * i, csc[i]);
	} else {
		age_set(im, AGE_SRC2_FMT0, 0);
	}
	if (f1)
		flow |= c->src1.op == AGE_OP_FLIP_ROT ?
			AGE_FLOW_ROT | AGE_FLOW_ROT_EN | AGE_FLOW_FRE(c->src1.mode) : AGE_FLOW_PASS;
	if (pic2)
		flow |= AGE_FLOW_SRC2_EN;
	age_set(im, AGE_FLOW, flow);
	age_set(im, AGE_SRC_SIZE, ((sw - 1) & 0xffff) | ((sh - 1) << 16));
	age_set(im, AGE_DST_SIZE, ((sw - 1) & 0xffff) | ((sh - 1) << 16));
	age_set(im, AGE_PATGEN, pat ? AGE_PATGEN_EN : 0);
	for (o = AGE_PAT_BOUND; o <= 0x0f0; o += 4)
		age_set(im, o, 0);
	if (pat) {
		v = c->src2.data[0] | ((uint32_t)c->src2.data[1] << 8) |
		    ((uint32_t)c->src2.data[2] << 16) | ((uint32_t)c->src2.data[3] << 24);
		age_set(im, AGE_PAT_BOUND, 0xffffffff);
		age_set(im, AGE_PAT_COLOR, (v << 24) | ((v >> 8 & 0xff) << 16) |
			((v >> 16 & 0xff) << 8) | (v >> 24));
	}
	if (f1 || pic2)
		age_set(im, AGE_DMA_SRC, 0);
	age_set(im, AGE_DMA_DST, AGE_INT_LL);
	if (c->blend.en) {
		/* driver blend bytes; only the values 0 and 1 were seen for the option bytes */
		v = c->blend.mode;
		if (b[0x01] == 1) {
			v |= 0x30000000;
			age_set(im, AGE_BLEND_ALPHA, 0);
		}
		if (b[0x08] == 1)
			v |= 0x01000000;
		if (b[0x09] == 1)
			v |= 0x02000000;
		if (b[0x08] == 1 || b[0x09] == 1)
			age_set(im, AGE_BLEND_KEY, 0);
		if (b[0x18] == 1)
			v |= 0x10;
		if (b[0x1d] == 1)
			v |= 0x100;
		if (b[0x1c] == 1)
			v |= 0x1000;
		age_set(im, AGE_BLEND_CTRL, v);
		v = age_blend_tab[c->blend.type];
		if (b[0x24] == 1)
			v |= 0x07;
		if (b[0x25] == 1)
			v |= 0x10;
		if (b[0x26] == 1)
			v |= 0x20;
		age_set(im, AGE_BLEND_TYPE, v);
		age_set(im, AGE_BLEND_CONST, ((uint32_t)b[0x14] << 24) | ((uint32_t)b[0x19] << 16) |
			((uint32_t)b[0x1a] << 8) | b[0x1b]);
		age_set(im, AGE_BLEND_EXT, b[0x27] == 1 ? 0x08000000 : 0);
	} else {
		age_set(im, AGE_BLEND_CTRL, 2);
		age_set(im, AGE_BLEND_TYPE, f1 ? age_blend_tab[2] : age_blend_tab[13]);
		age_set(im, AGE_BLEND_CONST, 0);
		age_set(im, AGE_BLEND_EXT, 0);
	}
	age_set(im, AGE_DITHER, 0);
	y8sel = src_rgb && fd->fmt == AGE_FMT_Y8;
	age_out_csc(fd, src_rgb && !fd->rgb && !y8sel, y8sel, t, csc);
	for (i = 0; i < 5; i++)
		age_set(im, AGE_OUT_CSC + 4 * i, csc[i]);
	for (i = 0; i < 4; i++)
		age_set(im, AGE_OUT_FMT0 + 4 * i, fd->pack[i]);
	for (p = 0; p < 3; p++)
		age_set(im, AGE_DST_ADDR0 + 4 * p, p < fd->planes ? c->dst.addr[p] : 0);
	age_set(im, AGE_LOFS_D, c->dst.lofs[0] |
		((fd->planes > 1 ? (uint32_t)c->dst.lofs[1] : 0) << 16));
	age_set(im, AGE_LOFS_E, fd->planes > 2 ? c->dst.lofs[2] : 0);
	age_set(im, AGE_LOFS_F, 0);
}

/* commands of one configuration's list: the writes, start, wait, end */
#define AGE_LL_MAX_CMDS		(AGE_IMG_WORDS + 3)

/*
 * Encode a configuration's list into ll (ll[2i] low word, ll[2i + 1]
 * high): its register writes, a write of 1 to CTRL that starts the
 * engine, a wait for it to go idle and the end of the list (the vendor's
 * age_drv_ll_fire_null_cmd sequence); im is scratch space. Returns the
 * number of commands, or -1 for a bad configuration.
 */
static inline int age_build_ll(const struct age_job_cfg *c, struct age_img *im, uint32_t *ll,
			       int max_cmds)
{
	int i, k = 0;

	if (age_check_cfg(c) || max_cmds < AGE_LL_MAX_CMDS)
		return -1;
	age_program(c, im);
	for (i = 0; i < AGE_IMG_WORDS; i++) {
		if (!im->set[i])
			continue;
		ll[2 * k] = im->v[i];
		ll[2 * k + 1] = AGE_LL_WRITE_HI(i * 4u);
		k++;
	}
	ll[2 * k] = AGE_CTRL_START;
	ll[2 * k + 1] = AGE_LL_WRITE_HI(AGE_CTRL);
	k++;
	ll[2 * k] = AGE_LL_WAIT_IDLE;
	ll[2 * k + 1] = AGE_LL_WAIT_HI;
	k++;
	ll[2 * k] = 0;
	ll[2 * k + 1] = 0;
	return k + 1;
}

#endif /* KDRV_AGE_LOGIC_H */
