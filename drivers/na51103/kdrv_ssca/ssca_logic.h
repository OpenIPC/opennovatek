/* SPDX-License-Identifier: GPL-2.0 */
/*
 * SSCA register map, job checks, scale factors, stripes and link-list
 * encoding, free of kernel dependencies so tests/kdrv_ssca_test.c can run
 * them on the host. Registers and sequences: docs/gfx2d.md, "SSCA".
 *
 * The register layout up to 0x94 is the one of NA51068's SSCA
 * (u_driver/source/2d_lib/ssca_reg.h, Novatek GPL SDK), checked against
 * NA51103's kdrv_ssca.ko, which also has the address high bits, the UV
 * addresses and the link list at 0x98..0xAC and 5-bit down rates.
 */
#ifndef KDRV_SSCA_LOGIC_H
#define KDRV_SSCA_LOGIC_H

#ifndef HOST_TEST
#include <linux/string.h>
#include <linux/types.h>
#endif
#include <kdrv_gfx2d/kdrv_ssca.h>

/* ---- registers ---- */
#define SSCA_CTRL		0x000
#define   SSCA_CTRL_RESET	(1u << 0)	/* soft reset, set then clear */
#define   SSCA_CTRL_START	(1u << 1)	/* single job; reads 1 while it runs */
#define   SSCA_CTRL_LL_FIRE	(1u << 8)	/* run the link list at SSCA_LL_ADDR */
#define   SSCA_CTRL_LL_STOP	(1u << 16)
#define SSCA_CFG		0x004
#define   SSCA_CFG_IN_FMT(x)	((x) & 0xf)
#define   SSCA_CFG_OUT_FMT(x)	(((x) & 0xf) << 4)
#define   SSCA_CFG_SCALE_EN	(1u << 12)
#define   SSCA_CFG_INTEGRAL_EN	(1u << 13)
#define   SSCA_CFG_YUV_IN(x)	(((x) & 3) << 16)
#define   SSCA_CFG_YUV_OUT(x)	(((x) & 3) << 18)
#define   SSCA_CFG_1555_WET(x)	(((x) & 0xff) << 20)	/* alpha of ARGB1555's 1 */
#define SSCA_INTEN		0x008
#define SSCA_INTSTS		0x00c	/* write 1 to clear */
#define   SSCA_INT_LL_END	(1u << 31)
#define   SSCA_INT_FRM_END	(1u << 30)
#define SSCA_IN_SIZE		0x020	/* [10:0] width, [28:16] height */
#define SSCA_IN_LOFS		0x028	/* [19:0] line offset, [31:28] address bits 35:32 */
#define SSCA_IN_ADDR		0x02c
#define SSCA_INIT_OFS		0x030	/* [8:0] integer, [31:16] fraction of the first sample */
#define SSCA_SCALE_CTRL		0x034	/* [0] H up, [1] V up, [6:2] H down rate, [11:7] V */
#define SSCA_SFACT		0x038	/* [15:0] H factor, [31:16] V factor */
#define SSCA_LPF_H_Y		0x03c	/* 2 words: coef0 | coef1 << 16, coef2 | coef3 << 16 */
#define SSCA_LPF_V_Y		0x044
#define SSCA_LPF_H_UV		0x04c	/* + [29:28] H, [31:30] V UV mode in the first word */
#define SSCA_LPF_V_UV		0x054
#define SSCA_ALPHA		0x05c	/* [7:0] alpha_trans_th, [15:8] alpha_val */
#define SSCA_H_WET		0x060	/* [7:0] A, [15:8] Y, [23:16] U, [31:24] V */
#define SSCA_OUT_SIZE		0x064	/* [12:0] width, [28:16] height */
#define SSCA_CLAMP_YU		0x068	/* Y min, Y max, U min, U max (bytes) */
#define SSCA_CLAMP_V		0x06c	/* V min, V max */
#define SSCA_OUT_LOFS		0x070	/* [19:0], [31:28] address bits 35:32 */
#define SSCA_OUT_ADDR		0x074
#define SSCA_LPF_H_A		0x080
#define SSCA_LPF_V_A		0x088
#define SSCA_V_WET		0x090
#define SSCA_DTH		0x094	/* output dither (not used) */
#define SSCA_IN_UV_HI		0x098	/* [31:28] address bits 35:32 */
#define SSCA_IN_UV		0x09c
#define SSCA_OUT_UV_HI		0x0a0
#define SSCA_OUT_UV		0x0a4
#define SSCA_LL_ADDR_HI		0x0a8	/* [31:28] address bits 35:32 */
#define SSCA_LL_ADDR		0x0ac
#define SSCA_REG_SIZE		0x0d0

/* ---- link list: 64-bit commands, low word first ---- */
#define SSCA_LL_WRITE_HI(off)	(0x8f000000u | ((off) & 0x1fffu))	/* lo: value */
#define SSCA_LL_NEXT_HI(pa)	(0x20000000u | ((uint32_t)(pa) >> 24))	/* lo: pa << 8 | id */
#define SSCA_LL_NEXT_LO(pa, id)	(((uint32_t)(pa) << 8) | ((id) & 0xfu))
#define SSCA_LL_END_HI		0u					/* lo: id */

/* ---- limits (vendor ssca_drv_flow_proc) ---- */
#define SSCA_MIN_SIZE		4
#define SSCA_MAX_SIZE		4096
#define SSCA_MAX_INTEGRAL_W	1024
#define SSCA_MAX_RATIO		16
#define SSCA_STRIPE_W		1024	/* input stripe width, 896 if the last one gets too narrow */
#define SSCA_STRIPE_W2		896
#define SSCA_STRIPE_OVERLAP	64
#define SSCA_MAX_STRIPES	5

struct ssca_fmt_info {
	uint8_t w_align, h_align;
	uint8_t bpp;		/* bytes per pixel of the first plane */
	uint8_t uv;		/* has a UV plane (1 byte per pixel pair per line pair) */
	uint8_t argb;
};

static const struct ssca_fmt_info ssca_fmt_tab[SSCA_FMT_MAX] = {
	[SSCA_FMT_Y8]		= { 1, 1, 1, 0, 0 },
	[SSCA_FMT_422VYUY]	= { 2, 1, 2, 0, 0 },
	[SSCA_FMT_422UYVY]	= { 2, 1, 2, 0, 0 },
	[SSCA_FMT_422YUYV]	= { 2, 1, 2, 0, 0 },
	[SSCA_FMT_422YVYU]	= { 2, 1, 2, 0, 0 },
	[SSCA_FMT_420SP_UV]	= { 2, 2, 1, 1, 0 },
	[SSCA_FMT_420SP_VU]	= { 2, 2, 1, 1, 0 },
	[SSCA_FMT_ARGB8888]	= { 1, 1, 4, 0, 1 },
	[SSCA_FMT_ARGB1555]	= { 1, 1, 2, 0, 1 },
};

/*
 * Low-pass filter taps by scale-down ratio (ratio * 1024 below 0x434, then
 * one row per further 0x100): c0, c1, c2 and the centre c3 of a symmetric
 * 7-tap filter, summing to 64. The vendor driver's table.
 */
static const uint16_t ssca_lpf_tab[13][4] = {
	{ 0, 0, 0, 64 }, { 0, 0, 3, 58 }, { 0, 0, 7, 50 }, { 0, 0, 11, 42 },
	{ 0, 1, 13, 36 }, { 0, 1, 15, 32 }, { 0, 2, 15, 30 }, { 0, 3, 15, 28 },
	{ 0, 4, 15, 26 }, { 1, 4, 15, 24 }, { 1, 5, 15, 22 }, { 2, 7, 14, 18 },
	{ 3, 8, 13, 16 },
};

static inline int ssca_lpf_idx(uint32_t in, uint32_t out)
{
	uint32_t r = (in << 10) / out;

	if (r < 0x434)
		return 0;
	r = (r - 0x401) / 0x100 + 1;
	return r > 12 ? 12 : (int)r;
}

/* scale factor of one direction */
struct ssca_rate {
	uint8_t up;		/* out > in */
	uint8_t dnrate;		/* integer part - 1 when scaling down */
	uint16_t sfact;		/* fraction, 16 bits */
};

static inline void ssca_cal_rate(uint32_t in, uint32_t out, struct ssca_rate *r)
{
	uint32_t f = ((in - 1) << 16) / (out - 1);

	r->up = in < out;
	r->sfact = (uint16_t)f;
	r->dnrate = r->up ? 0 : (uint8_t)((in - 1) / (out - 1) - 1);
}

/* input pixels per output pixel, 16.16 */
static inline uint32_t ssca_step(const struct ssca_rate *r)
{
	return r->up ? r->sfact : ((uint32_t)(r->dnrate + 1) << 16) + r->sfact;
}

struct ssca_stripe {
	uint16_t in_x, in_w;
	uint16_t out_x, out_w;
	uint16_t ofs_int, ofs_frac;	/* first sample, relative to in_x */
};

/*
 * Split a picture wider than one stripe into input stripes of
 * SSCA_STRIPE_W pixels overlapping by SSCA_STRIPE_OVERLAP. Each stripe
 * produces the output pixels whose first tap lies at least 1/4 overlap
 * before its right edge (an even count but for the last stripe), and
 * starts its scaler at that pixel's source position. Returns the number
 * of stripes, or -1.
 */
static inline int ssca_plan_stripes(uint32_t in_w, uint32_t out_w, uint32_t step,
				    struct ssca_stripe *st)
{
	uint32_t s = SSCA_STRIPE_W, o = SSCA_STRIPE_OVERLAP, rem, n, k, j;
	uint64_t pos;

	if (in_w <= SSCA_STRIPE_W) {
		st[0] = (struct ssca_stripe){ 0, (uint16_t)in_w, 0, (uint16_t)out_w, 0, 0 };
		return 1;
	}
	for (;;) {
		for (n = 1, rem = in_w; rem > s; n++)
			rem -= s - o;
		if (rem > o + 1 || s == SSCA_STRIPE_W2)
			break;
		s = SSCA_STRIPE_W2;
	}
	if (n > SSCA_MAX_STRIPES || rem <= o + 1)
		return -1;
	for (k = 0, j = 0; k < n; k++) {
		uint32_t x = k * (s - o), w = k + 1 < n ? s : in_w - x, c;

		pos = (uint64_t)j * step;
		if (pos < ((uint64_t)x << 16) || (pos >> 16) - x > 0x1ff)
			return -1;
		st[k].in_x = (uint16_t)x;
		st[k].in_w = (uint16_t)w;
		st[k].out_x = (uint16_t)j;
		st[k].ofs_int = (uint16_t)((pos >> 16) - x);
		st[k].ofs_frac = (uint16_t)pos;
		if (k + 1 == n) {
			c = out_w - j;
		} else {
			uint32_t lim = x + s - o / 4;

			for (c = 0; j + c < out_w; c++)
				if ((((uint64_t)(j + c) * step) >> 16) + 2 > lim)
					break;
			c &= ~1u;
		}
		if (!c || j + c > out_w)
			return -1;
		st[k].out_w = (uint16_t)c;
		j += c;
	}
	return (int)n;
}

/*
 * Check one configuration (vendor: format, alignment, bounds and ratio
 * checks of ssca_drv_flow_proc / ssca_drv_sca_proc; the open driver also
 * wants addresses and line offsets). 0 or -1.
 */
static inline int ssca_check_img(const struct ssca_img *im, uint32_t max_w)
{
	const struct ssca_fmt_info *f;

	if (im->fmt >= SSCA_FMT_MAX || im->data_type >= SSCA_TYPE_MAX)
		return -1;
	f = &ssca_fmt_tab[im->fmt];
	if (im->width < SSCA_MIN_SIZE || im->width > max_w ||
	    im->height < SSCA_MIN_SIZE || im->height > SSCA_MAX_SIZE)
		return -1;
	if ((im->width % f->w_align) || (im->height % f->h_align))
		return -1;
	if (!im->addr[0] || (f->uv && !im->addr[1]))
		return -1;
	if (im->lofs < (uint32_t)im->width * f->bpp)
		return -1;
	return 0;
}

static inline int ssca_check_cfg(const struct ssca_job_cfg *c)
{
	uint32_t a, b;

	if (c->op == SSCA_OP_INTEGRAL)
		return (c->in.fmt == SSCA_FMT_Y8 &&
			!ssca_check_img(&c->in, SSCA_MAX_INTEGRAL_W) &&
			c->out.addr[0] && c->out.width >= SSCA_MIN_SIZE &&
			c->out.height >= SSCA_MIN_SIZE) ? 0 : -1;
	if (c->op != SSCA_OP_SCALE)
		return -1;
	if (ssca_check_img(&c->in, SSCA_MAX_SIZE) || ssca_check_img(&c->out, SSCA_MAX_SIZE))
		return -1;
	/* Y8 in, colour out: the engine has nothing to put in the chroma */
	if (c->in.fmt == SSCA_FMT_Y8 && c->out.fmt != SSCA_FMT_Y8)
		return -1;
	a = c->in.width; b = c->out.width;
	if ((a > b ? a * 1024 / b : b * 1024 / a) > SSCA_MAX_RATIO * 1024)
		return -1;
	a = c->in.height; b = c->out.height;
	if ((a > b ? a * 1024 / b : b * 1024 / a) > SSCA_MAX_RATIO * 1024)
		return -1;
	return 0;
}

/* ---- register image of one stripe ---- */
#define SSCA_MAX_WRITES		40

struct ssca_write {
	uint32_t off, val;
};

/* in register order, as the vendor writes them */
static inline void ssca_sort_writes(struct ssca_write *w, int n)
{
	struct ssca_write t;
	int i, j;

	for (i = 1; i < n; i++) {
		t = w[i];
		for (j = i; j > 0 && w[j - 1].off > t.off; j--)
			w[j] = w[j - 1];
		w[j] = t;
	}
}

static inline int ssca_coef_writes(struct ssca_write *w, int n, uint32_t off0,
				   uint32_t off1, uint32_t off2, const uint16_t *c, uint32_t uv_mode)
{
	uint32_t a = c[0] | ((uint32_t)c[1] << 16), b = c[2] | ((uint32_t)c[3] << 16);

	w[n++] = (struct ssca_write){ off0, a };
	w[n++] = (struct ssca_write){ off0 + 4, b };
	w[n++] = (struct ssca_write){ off1, a | uv_mode };
	w[n++] = (struct ssca_write){ off1 + 4, b };
	w[n++] = (struct ssca_write){ off2, a };
	w[n++] = (struct ssca_write){ off2 + 4, b };
	return n;
}

/*
 * The register writes of stripe st of a scaling job (inten: the
 * interrupts this register set enables), in register order. Returns the
 * number of writes.
 */
static inline int ssca_program_scale(const struct ssca_job_cfg *c, const struct ssca_stripe *st,
				     uint32_t inten, struct ssca_write *w)
{
	const struct ssca_img *in = &c->in, *out = &c->out;
	const struct ssca_fmt_info *fi = &ssca_fmt_tab[in->fmt], *fo = &ssca_fmt_tab[out->fmt];
	struct ssca_rate hr, vr;
	const uint16_t *hc, *vc;
	uint32_t cfg, limited, ymin, ymax, uvmax, alpha_val, wet, n = 0;

	ssca_cal_rate(in->width, out->width, &hr);
	ssca_cal_rate(in->height, out->height, &vr);
	hc = ssca_lpf_tab[ssca_lpf_idx(in->width, out->width)];
	vc = ssca_lpf_tab[ssca_lpf_idx(in->height, out->height)];

	/* both YUV types from the input picture's, as the vendor programs them */
	cfg = SSCA_CFG_IN_FMT(in->fmt) | SSCA_CFG_OUT_FMT(out->fmt) | SSCA_CFG_SCALE_EN |
	      SSCA_CFG_YUV_IN(in->data_type) | SSCA_CFG_YUV_OUT(in->data_type);
	if (in->fmt == SSCA_FMT_ARGB1555)
		cfg |= SSCA_CFG_1555_WET(0xff);
	/* limited-range YUV keeps Y in 16..235, UV in 16..240 */
	limited = in->data_type != SSCA_TYPE_FRANGE && !fi->argb;
	ymin = limited ? 16 : 0;
	ymax = limited ? 235 : 255;
	uvmax = limited ? 240 : 255;
	/* YUV in, ARGB out: the alpha written is the source's alpha value */
	alpha_val = (!fi->argb && fo->argb) ? in->alpha : 0xff;
	wet = c->wet_en ? c->wet * 0x01010101u : 0xffffffffu;

#define W(o, v) do { w[n].off = (o); w[n].val = (v); n++; } while (0)
	/* the vendor's set starts with CTRL = 0 */
	W(SSCA_CTRL, 0);
	W(SSCA_CFG, cfg);
	W(SSCA_INTEN, inten);
	W(SSCA_IN_SIZE, (st->in_w & 0x7ff) | ((uint32_t)(in->height & 0x1fff) << 16));
	W(SSCA_IN_LOFS, in->lofs & 0xfffff);
	W(SSCA_IN_ADDR, in->addr[0] + (uint32_t)st->in_x * fi->bpp);
	W(SSCA_INIT_OFS, (st->ofs_int & 0x1ff) | ((uint32_t)st->ofs_frac << 16));
	W(SSCA_SCALE_CTRL, hr.up | (vr.up << 1) | ((hr.dnrate & 0x1f) << 2) |
			   ((uint32_t)(vr.dnrate & 0x1f) << 7));
	W(SSCA_SFACT, hr.sfact | ((uint32_t)vr.sfact << 16));
	n = ssca_coef_writes(w, n, SSCA_LPF_H_Y, SSCA_LPF_H_UV, SSCA_LPF_H_A, hc,
			     (2u << 28) | (2u << 30));
	/* the vertical ones: Y, UV, A at 0x44, 0x54, 0x88 */
	n = ssca_coef_writes(w, n, SSCA_LPF_V_Y, SSCA_LPF_V_UV, SSCA_LPF_V_A, vc, 0);
	W(SSCA_ALPHA, out->alpha | (alpha_val << 8));
	W(SSCA_H_WET, wet);
	W(SSCA_OUT_SIZE, (st->out_w & 0x1fff) | ((uint32_t)(out->height & 0x1fff) << 16));
	W(SSCA_CLAMP_YU, ymin | (ymax << 8) | (ymin << 16) | (uvmax << 24));
	W(SSCA_CLAMP_V, ymin | (uvmax << 8));
	W(SSCA_OUT_LOFS, out->lofs & 0xfffff);
	W(SSCA_OUT_ADDR, out->addr[0] + (uint32_t)st->out_x * fo->bpp);
	W(SSCA_V_WET, wet);
	W(SSCA_IN_UV_HI, 0);
	W(SSCA_IN_UV, fi->uv ? in->addr[1] + st->in_x : 0);
	W(SSCA_OUT_UV_HI, 0);
	W(SSCA_OUT_UV, fo->uv ? out->addr[1] + st->out_x : 0);
#undef W
	ssca_sort_writes(w, (int)n);
	return (int)n;
}

/* integral image of a Y8 picture (one stripe) */
static inline int ssca_program_integral(const struct ssca_job_cfg *c, uint32_t inten,
					struct ssca_write *w)
{
	int n = 0;

#define W(o, v) do { w[n].off = (o); w[n].val = (v); n++; } while (0)
	W(SSCA_CFG, SSCA_CFG_IN_FMT(c->in.fmt) | SSCA_CFG_INTEGRAL_EN);
	W(SSCA_INTEN, inten);
	W(SSCA_IN_SIZE, (c->in.width & 0x7ff) | ((uint32_t)(c->in.height & 0x1fff) << 16));
	W(SSCA_IN_LOFS, c->in.lofs & 0xfffff);
	W(SSCA_IN_ADDR, c->in.addr[0]);
	W(SSCA_ALPHA, 0xff00);
	W(SSCA_OUT_SIZE, (c->out.width & 0x1fff) | ((uint32_t)(c->out.height & 0x1fff) << 16));
	W(SSCA_OUT_LOFS, c->out.lofs & 0xfffff);
	W(SSCA_OUT_ADDR, c->out.addr[0]);
#undef W
	return n;
}

/* ---- link list of one configuration ---- */

/* commands needed at most: every stripe's writes, an alignment pad, a next */
#define SSCA_LL_MAX_CMDS	(SSCA_MAX_STRIPES * (SSCA_MAX_WRITES + 2) + 1)

/*
 * Encode a configuration's link list into ll (64-bit commands, little
 * endian words: ll[2i] low, ll[2i + 1] high) for a buffer at physical
 * address pa (16-byte aligned). Every stripe is a register set followed
 * by "next" to the following command, which runs it and goes on; the last
 * one ends the list, which runs it and raises the list-end interrupt.
 * The address after a "next" must be 16-byte aligned: the last write is
 * repeated when it is not (as the vendor driver does). Returns the number
 * of commands, or -1 for a bad configuration.
 */
static inline int ssca_build_ll(const struct ssca_job_cfg *c, uint32_t pa, uint32_t *ll,
				int max_cmds)
{
	struct ssca_write w[SSCA_MAX_WRITES];
	struct ssca_stripe st[SSCA_MAX_STRIPES];
	struct ssca_rate hr;
	int ns, s, i, n, k = 0;

	if (ssca_check_cfg(c))
		return -1;
	if (c->op == SSCA_OP_INTEGRAL) {
		ns = 1;
	} else {
		ssca_cal_rate(c->in.width, c->out.width, &hr);
		ns = ssca_plan_stripes(c->in.width, c->out.width, ssca_step(&hr), st);
		if (ns < 1)
			return -1;
	}
	for (s = 0; s < ns; s++) {
		n = c->op == SSCA_OP_INTEGRAL ?
			ssca_program_integral(c, SSCA_INT_FRM_END, w) :
			ssca_program_scale(c, &st[s], SSCA_INT_FRM_END, w);
		if (k + n + 2 > max_cmds)
			return -1;
		for (i = 0; i < n; i++, k++) {
			ll[2 * k] = w[i].val;
			ll[2 * k + 1] = SSCA_LL_WRITE_HI(w[i].off);
		}
		if (s + 1 < ns) {
			/* the next command's successor must be 16-byte aligned */
			if ((pa + (uint32_t)(k + 1) * 8) & 0xf) {
				ll[2 * k] = ll[2 * k - 2];
				ll[2 * k + 1] = ll[2 * k - 1];
				k++;
			}
			ll[2 * k] = SSCA_LL_NEXT_LO(pa + (uint32_t)(k + 1) * 8, 0);
			ll[2 * k + 1] = SSCA_LL_NEXT_HI(pa + (uint32_t)(k + 1) * 8);
			k++;
		}
	}
	ll[2 * k] = 0;
	ll[2 * k + 1] = SSCA_LL_END_HI;
	return k + 1;
}

#endif /* KDRV_SSCA_LOGIC_H */
