// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: 2D graphics on pictures in HDAL memory (hd_gfx_*).
 *
 * Scaling goes to the chip's scaler, copies, rotations, rectangles and
 * straight lines to its 2D engine (src/<chiparch>/gfx.c); slanted lines,
 * memset and the arithmetic are done here on the CPU, as Novatek's NA51103
 * library does the first and the last. A call's jobs go to the kernel in
 * one request; a job list (hd_gfx_begin_job .. hd_gfx_end_job) sends each
 * run of jobs for one engine operation in one request.
 *
 * Pictures: p_phy_addr[0] is the first plane; a line offset or a further
 * plane left 0 is taken as the picture's own (lines packed, a 4:2:0 UV
 * plane right after the Y plane), which is all the vendor library ever
 * takes. The checks and their results are the vendor library's (HD_ERR_NG
 * for a parameter the engines cannot take, HD_ERR_PARAM for an address
 * outside HDAL memory); where it would write outside the destination (a
 * rotated window, a hollow rectangle's outer bars, a line's thickness)
 * this library checks or clips instead.
 */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include <hdal_chip.h>
#include "hdal_int.h"

#define GFX_MAX_JOBS	256	/* per kernel request */
#define GFX_MAX_LISTS	16

static pthread_mutex_t gfx_lock = PTHREAD_MUTEX_INITIALIZER;
static int gfx_ready;

/* ---- pictures ---- */

#define FMT_YUV422_2P	0x52100422u
#define FMT_YUV_A	0x51181444u

/* bytes a pixel of plane 0 takes */
static unsigned int fmt_bytes(HD_VIDEO_PXLFMT f)
{
	switch ((UINT32)f) {
	case HD_VIDEO_PXLFMT_Y8:
	case HD_VIDEO_PXLFMT_YUV420:
	case HD_VIDEO_PXLFMT_RGB888_PLANAR:
	case HD_VIDEO_PXLFMT_I8:
		return 1;
	case HD_VIDEO_PXLFMT_RGB888:
	case 0x21181888:
	case HD_VIDEO_PXLFMT_YUV444_ONE:
	case FMT_YUV_A:
		return 3;
	case HD_VIDEO_PXLFMT_ARGB8888:
		return 4;
	}
	return 2;
}

/* the window (x, y, w, h) of img */
static void make_win(const HD_GFX_IMG_BUF *img, INT32 x, INT32 y, UINT32 w, UINT32 h, struct hd_gfx_win *o)
{
	unsigned int b = fmt_bytes(img->format), k;
	UINT32 lofs0 = img->lineoffset[0] ? img->lineoffset[0] : img->dim.w * b;

	memset(o, 0, sizeof(*o));
	o->fmt = img->format;
	o->ddr = img->ddr_id;
	o->w = w;
	o->h = h;
	o->lofs[0] = lofs0;
	o->addr[0] = img->p_phy_addr[0] + (UINTPTR)y * lofs0 + (UINTPTR)x * b;
	if (img->format == HD_VIDEO_PXLFMT_YUV420) {
		UINTPTR pa1 = img->p_phy_addr[1] ? img->p_phy_addr[1] : img->p_phy_addr[0] + (UINTPTR)lofs0 * img->dim.h;

		o->lofs[1] = img->lineoffset[1] ? img->lineoffset[1] : lofs0;
		o->addr[1] = pa1 + (UINTPTR)(y / 2) * o->lofs[1] + (UINTPTR)x;
	} else if (img->format == HD_VIDEO_PXLFMT_RGB888_PLANAR || (UINT32)img->format == FMT_YUV_A) {
		unsigned int planes = img->format == HD_VIDEO_PXLFMT_RGB888_PLANAR ? 3 : 2;

		for (k = 1; k < planes; k++) {
			UINTPTR pa = img->p_phy_addr[k] ? img->p_phy_addr[k] :
				     img->p_phy_addr[0] + (UINTPTR)k * img->dim.w * img->dim.h;

			o->lofs[k] = img->lineoffset[k] ? img->lineoffset[k] : img->dim.w;
			o->addr[k] = pa + (UINTPTR)y * o->lofs[k] + (UINTPTR)x;
		}
	}
}

/* what the engines need of a picture */
static int img_ok(const HD_GFX_IMG_BUF *img, int age)
{
	return img->dim.w && img->dim.h && hd_chip_gfx_fmt_ok(age, img->format) && img->p_phy_addr[0] &&
	       img->ddr_id <= 7;
}

/* the address is in HDAL memory of that DDR */
static int img_addr_ok(const HD_GFX_IMG_BUF *img)
{
	unsigned int ddr;

	return img->p_phy_addr[0] && hd_chip_ddr_of_pa(img->p_phy_addr[0], &ddr) == 0 && ddr == img->ddr_id;
}

static int inside(const HD_GFX_IMG_BUF *img, INT32 x, INT32 y, INT64 w, INT64 h)
{
	return x >= 0 && y >= 0 && w > 0 && h > 0 && x + w <= (INT64)img->dim.w && y + h <= (INT64)img->dim.h;
}

static int is_yuv_2p(HD_VIDEO_PXLFMT f)
{
	return f == HD_VIDEO_PXLFMT_YUV420 || (UINT32)f == FMT_YUV422_2P;
}

/* ---- a plan: the jobs of a call or a list, in order ---- */

enum step_kind { ST_SCALE, ST_AGE, ST_SLANT, ST_ARITH, ST_MEMSET, ST_CHIP };

struct step {
	enum step_kind kind;
	enum hd_gfx_age_op op;
	struct hd_gfx_win in, out;	/* ST_SCALE */
	struct hd_gfx_age_job age;	/* ST_AGE */
	HD_GFX_DRAW_LINE line;		/* ST_SLANT (coordinates aligned) */
	HD_GFX_ARITHMETIC arith;	/* ST_ARITH */
	HD_GFX_DRAW_RECT rect;		/* ST_MEMSET */
	struct hd_gfx_draw draw;	/* ST_CHIP */
};

struct plan {
	struct step *s;
	unsigned int n, cap;
	int used;			/* a list handle in use */
};

static struct step *plan_add(struct plan *p, enum step_kind k)
{
	struct step *s;

	if (p->n == p->cap) {
		unsigned int cap = p->cap ? p->cap * 2 : 8;
		struct step *ns = realloc(p->s, cap * sizeof(*ns));

		if (!ns)
			return NULL;
		p->s = ns;
		p->cap = cap;
	}
	s = &p->s[p->n++];
	memset(s, 0, sizeof(*s));
	s->kind = k;
	return s;
}

static void plan_free(struct plan *p)
{
	free(p->s);
	p->s = NULL;
	p->n = p->cap = 0;
}

static HD_RESULT add_age(struct plan *p, enum hd_gfx_age_op op, const struct hd_gfx_age_job *j)
{
	struct step *s = plan_add(p, ST_AGE);

	if (!s)
		return HD_ERR_NOMEM;
	s->op = op;
	s->age = *j;
	return HD_OK;
}

/* ---- the operations: checks, then steps ---- */

#ifdef HDAL_GFX_CHIP_DRAW
/* a drawing the chip does its own way (hdal_int.h, struct hd_gfx_draw) */
static HD_RESULT add_chip(struct plan *p, const struct hd_gfx_draw *d)
{
	HD_RESULT r = hd_chip_gfx_draw_check(d);
	struct step *s;

	if (r != HD_OK)
		return r;
	if (!(s = plan_add(p, ST_CHIP)))
		return HD_ERR_NOMEM;
	s->draw = *d;
	return HD_OK;
}
#endif

static HD_RESULT plan_scale(struct plan *p, const HD_GFX_SCALE *a)
{
	const HD_IRECT *sr = &a->src_region, *dr = &a->dst_region;
	struct step *s;

	if (!img_addr_ok(&a->src_img) || !img_addr_ok(&a->dst_img))
		return HD_ERR_PARAM;
	if (!img_ok(&a->dst_img, 0) || !img_ok(&a->src_img, 0) || !inside(&a->dst_img, dr->x, dr->y, dr->w, dr->h) ||
	    !inside(&a->src_img, sr->x, sr->y, sr->w, sr->h))
		return HD_ERR_NG;
	/* at most 16 times either way */
	if ((INT64)dr->w * 16 < sr->w || (INT64)sr->w * 16 < dr->w || (INT64)dr->h * 16 < sr->h ||
	    (INT64)sr->h * 16 < dr->h)
		return HD_ERR_NG;
	if (!(s = plan_add(p, ST_SCALE)))
		return HD_ERR_NOMEM;
	make_win(&a->src_img, sr->x, sr->y, sr->w, sr->h, &s->in);
	make_win(&a->dst_img, dr->x, dr->y, dr->w, dr->h, &s->out);
	return HD_OK;
}

static HD_RESULT plan_copy(struct plan *p, const HD_GFX_IMG_BUF *src, const HD_IRECT *sr, const HD_GFX_IMG_BUF *dst,
			   INT32 dx, INT32 dy, int blend, UINT32 key)
{
	struct hd_gfx_age_job j;

	if (!img_addr_ok(src) || !img_addr_ok(dst))
		return HD_ERR_PARAM;
	if (!img_ok(dst, 1) || !img_ok(src, 1) || !inside(src, sr->x, sr->y, sr->w, sr->h) ||
	    !inside(dst, dx, dy, sr->w, sr->h))
		return HD_ERR_NG;
#ifdef HDAL_GFX_CHIP_DRAW
	{
		struct hd_gfx_draw d;

		memset(&d, 0, sizeof(d));
		d.op = HD_GFX_DOP_COPY;
		make_win(src, sr->x, sr->y, sr->w, sr->h, &d.src);
		make_win(dst, 0, 0, dst->dim.w, dst->dim.h, &d.dst);
		d.x0 = dx;
		d.y0 = dy;
		d.blend = blend;
		d.color = key;
		return add_chip(p, &d);
	}
#else
	(void)key;
#endif
	memset(&j, 0, sizeof(j));
	j.src1 = 1;
	make_win(src, sr->x, sr->y, sr->w, sr->h, &j.s1);
	make_win(dst, dx, dy, sr->w, sr->h, &j.d);
	j.blend = blend;
	return add_age(p, HD_GFX_AGE_COPY, &j);
}

static unsigned int rot_mode(UINT32 angle)
{
	switch (angle) {
	case HD_VIDEO_DIR_ROTATE_90:
		return 1;
	case HD_VIDEO_DIR_ROTATE_180:
		return 2;
	case HD_VIDEO_DIR_ROTATE_270:
		return 3;
	case HD_VIDEO_DIR_MIRRORY:
		return 4;
	case HD_VIDEO_DIR_MIRRORY | HD_VIDEO_DIR_ROTATE_90:
		return 5;
	case HD_VIDEO_DIR_MIRRORX:
		return 6;
	case HD_VIDEO_DIR_MIRRORY | HD_VIDEO_DIR_ROTATE_270:
		return 7;
	}
	return 0;
}

static HD_RESULT plan_rotate(struct plan *p, const HD_GFX_ROTATE *a)
{
	const HD_IRECT *sr = &a->src_region;
	unsigned int mode = rot_mode(a->angle);
	struct hd_gfx_age_job j;
	INT64 ow, oh;

	if (!img_addr_ok(&a->src_img) || !img_addr_ok(&a->dst_img))
		return HD_ERR_PARAM;
#ifdef HDAL_GFX_CHIP_DRAW
	{
		struct hd_gfx_draw d;
		HD_RESULT r;

		memset(&d, 0, sizeof(d));
		d.op = HD_GFX_DOP_ROTATE;
		d.rot_mode = mode;
		d.src.fmt = a->src_img.format;
		d.dst.fmt = a->dst_img.format;
		if ((r = hd_chip_gfx_draw_check(&d)) != HD_OK)
			return r;
		/* the API's checks: the region in the source, the rotated region in the destination */
		if (!img_ok(&a->dst_img, 1) || !img_ok(&a->src_img, 1) ||
		    !inside(&a->src_img, sr->x, sr->y, sr->w, sr->h) ||
		    !inside(&a->dst_img, a->dst_pos.x, a->dst_pos.y, mode & 1 ? sr->h : sr->w,
			    mode & 1 ? sr->w : sr->h))
			return HD_ERR_NG;
		make_win(&a->src_img, 0, 0, a->src_img.dim.w, a->src_img.dim.h, &d.src);
		make_win(&a->dst_img, 0, 0, a->dst_img.dim.w, a->dst_img.dim.h, &d.dst);
		d.x0 = a->dst_pos.x;
		d.y0 = a->dst_pos.y;
		return add_chip(p, &d);
	}
#endif
	if (!img_ok(&a->dst_img, 1) || !img_ok(&a->src_img, 1) || !inside(&a->src_img, sr->x, sr->y, sr->w, sr->h) ||
	    !mode)
		return HD_ERR_NG;
	ow = mode & 1 ? sr->h : sr->w;
	oh = mode & 1 ? sr->w : sr->h;
	if (!inside(&a->dst_img, a->dst_pos.x, a->dst_pos.y, ow, oh))
		return HD_ERR_NG;
	memset(&j, 0, sizeof(j));
	j.src1 = 1;
	j.rot_mode = mode;
	make_win(&a->src_img, sr->x, sr->y, sr->w, sr->h, &j.s1);
	make_win(&a->dst_img, a->dst_pos.x, a->dst_pos.y, (UINT32)ow, (UINT32)oh, &j.d);
	return add_age(p, HD_GFX_AGE_ROTATE, &j);
}

/* one bar of colour, clipped to the picture */
static HD_RESULT add_bar(struct plan *p, enum hd_gfx_age_op op, const HD_GFX_IMG_BUF *img, UINT32 color, INT64 x, INT64 y,
			 INT64 w, INT64 h)
{
	struct hd_gfx_age_job j;

	if (x + w > (INT64)img->dim.w)
		w = (INT64)img->dim.w - x;
	if (y + h > (INT64)img->dim.h)
		h = (INT64)img->dim.h - y;
	if (w <= 0 || h <= 0)
		return HD_OK;
	memset(&j, 0, sizeof(j));
	j.pattern = 1;
	j.color = color;
	make_win(img, (INT32)x, (INT32)y, (UINT32)w, (UINT32)h, &j.d);
	j.s2 = j.d;
	memset(j.s2.addr, 0, sizeof(j.s2.addr));
	j.s2.ddr = 0;
	return add_age(p, op, &j);
}

static HD_RESULT plan_rect(struct plan *p, const HD_GFX_DRAW_RECT *a)
{
	INT32 x = a->rect.x, y = a->rect.y, w = a->rect.w, h = a->rect.h;
	UINT32 t = a->thickness;
	HD_RESULT r;

	if (is_yuv_2p(a->dst_img.format)) {
		x &= ~1;
		y &= ~1;
	}
	if (a->type != HD_GFX_RECT_SOLID && a->type != HD_GFX_RECT_HOLLOW)
		return HD_ERR_NG;
	if (!img_ok(&a->dst_img, 1) || !inside(&a->dst_img, x, y, w, h))
		return HD_ERR_NG;
#ifdef HDAL_GFX_CHIP_DRAW
	if (a->type == HD_GFX_RECT_SOLID || ((INT64)t < w && (INT64)t < h)) {
		struct hd_gfx_draw d;

		memset(&d, 0, sizeof(d));
		d.op = HD_GFX_DOP_RECT;
		make_win(&a->dst_img, 0, 0, a->dst_img.dim.w, a->dst_img.dim.h, &d.dst);
		d.x0 = x;
		d.y0 = y;
		d.w = (UINT32)w;
		d.h = (UINT32)h;
		d.color = a->color;
		d.hollow = a->type == HD_GFX_RECT_HOLLOW;
		return add_chip(p, &d);
	}
#endif
	if (a->type == HD_GFX_RECT_SOLID)
		return add_bar(p, HD_GFX_AGE_RECT, &a->dst_img, a->color, x, y, w, h);
	if ((INT64)t >= w || (INT64)t >= h)
		return HD_ERR_NG;
	/* the vendor's four bars: top and left inside, right and bottom just outside */
	if ((r = add_bar(p, HD_GFX_AGE_RECT, &a->dst_img, a->color, x, y, w, t)) ||
	    (r = add_bar(p, HD_GFX_AGE_RECT, &a->dst_img, a->color, (INT64)x + w, y, t, h)) ||
	    (r = add_bar(p, HD_GFX_AGE_RECT, &a->dst_img, a->color, x, (INT64)y + h, (INT64)w + t, t)))
		return r;
	return add_bar(p, HD_GFX_AGE_RECT, &a->dst_img, a->color, x, y, t, h);
}

static HD_RESULT plan_line(struct plan *p, const HD_GFX_DRAW_LINE *a)
{
	HD_GFX_DRAW_LINE l = *a;
	const HD_GFX_IMG_BUF *img = &l.dst_img;
	struct step *s;

	if (is_yuv_2p(img->format)) {
		l.start.x &= ~1u;
		l.start.y &= ~1u;
		l.end.x &= ~1u;
		l.end.y &= ~1u;
	}
	if (!img_ok(img, 1) || l.start.x > img->dim.w || l.end.x > img->dim.w || l.start.y > img->dim.h ||
	    l.end.y > img->dim.h || l.thickness >= img->dim.w || l.thickness >= img->dim.h)
		return HD_ERR_NG;
#ifdef HDAL_GFX_CHIP_DRAW
	{
		struct hd_gfx_draw d;

		memset(&d, 0, sizeof(d));
		d.op = HD_GFX_DOP_LINE;
		make_win(img, 0, 0, img->dim.w, img->dim.h, &d.dst);
		d.x0 = (INT32)l.start.x;
		d.y0 = (INT32)l.start.y;
		d.x1 = (INT32)l.end.x;
		d.y1 = (INT32)l.end.y;
		d.color = l.color;
		return add_chip(p, &d);
	}
#endif
	if (l.start.x != l.end.x && l.start.y != l.end.y) {
		/* slanted: the CPU (the vendor's two formats) */
		if (img->format != HD_VIDEO_PXLFMT_YUV420 && img->format != HD_VIDEO_PXLFMT_ARGB1555)
			return HD_ERR_NG;
		if (!(s = plan_add(p, ST_SLANT)))
			return HD_ERR_NOMEM;
		s->line = l;
		return HD_OK;
	}
	/* straight: a bar from the left / top point, the thickness down / to the right */
	if (l.start.y == l.end.y)
		return add_bar(p, HD_GFX_AGE_LINE, img, l.color, l.start.x < l.end.x ? l.start.x : l.end.x, l.start.y,
			       l.start.x < l.end.x ? l.end.x - l.start.x : l.start.x - l.end.x, l.thickness);
	return add_bar(p, HD_GFX_AGE_LINE, img, l.color, l.start.x, l.start.y < l.end.y ? l.start.y : l.end.y,
		       l.thickness, l.start.y < l.end.y ? l.end.y - l.start.y : l.start.y - l.end.y);
}

static HD_RESULT plan_memset(struct plan *p, const HD_GFX_DRAW_RECT *a)
{
	struct step *s;

	if (!img_ok(&a->dst_img, 1) || !inside(&a->dst_img, a->rect.x, a->rect.y, a->rect.w, a->rect.h))
		return HD_ERR_NG;
	if (!(s = plan_add(p, ST_MEMSET)))
		return HD_ERR_NOMEM;
	s->rect = *a;
	return HD_OK;
}

static HD_RESULT plan_arith(struct plan *p, const HD_GFX_ARITHMETIC *a)
{
	struct step *s;

	if (!a->p_op1 || !a->p_op2 || !a->p_out || !a->size || (a->bits != 8 && a->bits != 16))
		return HD_ERR_PARAM;
	if (a->operation != HD_GFX_ARITH_OP_PLUS && a->operation != HD_GFX_ARITH_OP_MINUS &&
	    a->operation != HD_GFX_ARITH_OP_MULTIPLY)
		return HD_ERR_NOT_SUPPORT;
	if (!(s = plan_add(p, ST_ARITH)))
		return HD_ERR_NOMEM;
	s->arith = *a;
	return HD_OK;
}

/* ---- the CPU's jobs ---- */

struct map {
	unsigned char *va;
	UINT32 len;
};

static unsigned char *map_plane(struct map *m, UINTPTR pa, UINT32 len)
{
	m->len = len;
	m->va = hd_mem_map(0, pa, len);
	return m->va;
}

static void unmap(struct map *m)
{
	if (m->va)
		hd_mem_unmap(m->va);
	m->va = NULL;
}

static void cpu_arith(const HD_GFX_ARITHMETIC *a)
{
	UINT32 i;

	if (a->bits == 8) {
		const uint8_t *x = (const uint8_t *)a->p_op1, *y = (const uint8_t *)a->p_op2;
		uint8_t *o = (uint8_t *)a->p_out;

		for (i = 0; i < a->size; i++)
			o[i] = (uint8_t)(a->operation == HD_GFX_ARITH_OP_PLUS ? x[i] + y[i] :
					 a->operation == HD_GFX_ARITH_OP_MINUS ? x[i] - y[i] : x[i] * y[i]);
	} else {
		const uint16_t *x = (const uint16_t *)a->p_op1, *y = (const uint16_t *)a->p_op2;
		uint16_t *o = (uint16_t *)a->p_out;

		for (i = 0; i < a->size; i++)
			o[i] = (uint16_t)(a->operation == HD_GFX_ARITH_OP_PLUS ? (UINT32)x[i] + y[i] :
					  a->operation == HD_GFX_ARITH_OP_MINUS ? (UINT32)x[i] - y[i] :
					  (UINT32)x[i] * y[i]);
	}
}

/* the raw value of every pixel of the rectangle: the colour's low bytes, for 4:2:0 then Cr, Cb */
static HD_RESULT cpu_memset(const HD_GFX_DRAW_RECT *a)
{
	struct hd_gfx_win w;
	struct map m0 = { 0 }, m1 = { 0 };
	unsigned int b = fmt_bytes(a->dst_img.format), k;
	UINT32 x, y;

	make_win(&a->dst_img, a->rect.x, a->rect.y, a->rect.w, a->rect.h, &w);
	if (!map_plane(&m0, w.addr[0], w.lofs[0] * (w.h - 1) + w.w * b))
		return HD_ERR_SYS;
	for (y = 0; y < w.h; y++)
		for (x = 0; x < w.w; x++)
			for (k = 0; k < b; k++)
				m0.va[y * w.lofs[0] + x * b + k] = (unsigned char)(a->color >> (8 * k));
	if (a->dst_img.format == HD_VIDEO_PXLFMT_YUV420 && w.h >= 2) {
		if (!map_plane(&m1, w.addr[1], w.lofs[1] * (w.h / 2 - 1) + w.w)) {
			unmap(&m0);
			return HD_ERR_SYS;
		}
		for (y = 0; y < w.h / 2; y++)
			for (x = 0; x + 1 < w.w; x += 2) {
				m1.va[y * w.lofs[1] + x] = (unsigned char)(a->color >> 8);
				m1.va[y * w.lofs[1] + x + 1] = (unsigned char)(a->color >> 16);
			}
		unmap(&m1);
	}
	unmap(&m0);
	return HD_OK;
}

/*
 * A slanted line, as the vendor library draws it: along the major axis,
 * every pixel within the thickness of the line, measured along the minor
 * axis (in 1/256 pixel), is set to the colour. The minor position steps in
 * 1/4096 pixel. 4:2:0 chroma: the same test at every second position of
 * both axes, written to the pair's Cr, Cb.
 */
struct slant {
	int32_t a0, b0, a1, b1;		/* major start / end, minor start / end */
	int32_t t, amax, bmax;		/* thickness, last major / minor position */
};

/* the minor-axis range [lo, hi] around the line at position c (pixels) */
static int slant_range(const struct slant *s, int32_t c, int32_t *lo, int32_t *hi)
{
	int32_t l = c - (s->t + 1), h = c + s->t + 1;

	if (l < 0) {
		l = 0;
		h = h < 0 ? 0 : (h > s->bmax ? s->bmax : h);
	} else {
		if (l > s->bmax)
			l = s->bmax;
		if (h > s->bmax)
			h = s->bmax;
	}
	*lo = l;
	*hi = h;
	return l <= h;
}

/* within the thickness at (a, b) */
static int slant_hit(const struct slant *s, int32_t a, int32_t b)
{
	int64_t den = (int64_t)s->a0 - s->a1;
	int64_t num = ((int64_t)b * den + (int64_t)s->a1 * s->b0 - (int64_t)s->b1 * s->a0 +
		       (int64_t)(s->b1 - s->b0) * a) * 256;
	int64_t d = den ? num / den : 0;

	return (d < 0 ? -d : d) <= (int64_t)s->t * 256;
}

static int32_t clamp_i(int32_t v, int32_t lo, int32_t hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static HD_RESULT cpu_slant(const HD_GFX_DRAW_LINE *l)
{
	const HD_GFX_IMG_BUF *img = &l->dst_img;
	int yuv = img->format == HD_VIDEO_PXLFMT_YUV420;
	int steep = abs((int)l->start.x - (int)l->end.x) <= abs((int)l->start.y - (int)l->end.y);
	struct hd_gfx_win w;
	struct map m0 = { 0 }, m1 = { 0 };
	struct slant s;
	int32_t a, c, step, lo, hi, b;
	unsigned int bpp = yuv ? 1 : 2;
	uint8_t Y = 0, cb = 0, cr = 0;
	uint16_t px = 0;

	make_win(img, 0, 0, img->dim.w, img->dim.h, &w);
	if (!map_plane(&m0, w.addr[0], w.lofs[0] * img->dim.h))
		return HD_ERR_SYS;
	if (yuv && !map_plane(&m1, w.addr[1], w.lofs[1] * (img->dim.h / 2))) {
		unmap(&m0);
		return HD_ERR_SYS;
	}
	if (yuv) {
		/* the colour's bytes 1..3 are R, G, B (the vendor's 4:2:0 lines); BT.601 full range */
		int32_t R = (l->color >> 8) & 0xff, G = (l->color >> 16) & 0xff, B = (l->color >> 24) & 0xff;
		int32_t v = (R * 0x4c9 + G * 0x964 + B * 0x1d3 + 0x800) >> 12;
		int32_t u = R * -0x2b4 + G * -0x550 + B * 0x800, q = R * 0x800 + G * -0x6b4 + B * -0x14d;

		Y = (uint8_t)(v > 255 ? 255 : v);
		u = u < 0 ? -((0x800 - u) >> 12) : (u + 0x800) >> 12;
		q = q < 0 ? -((0x800 - q) >> 12) : (q + 0x800) >> 12;
		cb = (uint8_t)(clamp_i(u, -128, 127) + 128);
		cr = (uint8_t)(clamp_i(q, -128, 127) + 128);
	} else {
		/* ARGB1555: byte 0 bit 0 the alpha, bytes 1..3 R, G, B (5 bits each) */
		px = (uint16_t)((l->color & 1) << 15 | ((l->color >> 8) & 0x1f) << 10 | ((l->color >> 16) & 0x1f) << 5 |
				((l->color >> 24) & 0x1f));
	}
	memset(&s, 0, sizeof(s));
	s.t = (int32_t)l->thickness;
	if (steep) {	/* along y */
		s.a0 = l->start.y; s.b0 = l->start.x; s.a1 = l->end.y; s.b1 = l->end.x;
		s.amax = img->dim.h - 1;
		s.bmax = img->dim.w - 1;
	} else {
		s.a0 = l->start.x; s.b0 = l->start.y; s.a1 = l->end.x; s.b1 = l->end.y;
		s.amax = img->dim.w - 1;
		s.bmax = img->dim.h - 1;
	}
	if (s.a1 < s.a0) {
		int32_t ta = s.a0, tb = s.b0;

		s.a0 = s.a1; s.b0 = s.b1; s.a1 = ta; s.b1 = tb;
	}
	step = (int32_t)(((int64_t)(s.b0 - s.b1) * 4096) / (s.a0 - s.a1));
	for (a = s.a0, c = s.b0 * 4096; a <= s.a1; a++, c += step) {
		if (a < 0 || a > s.amax || !slant_range(&s, c >> 12, &lo, &hi))
			continue;
		for (b = lo; b <= hi; b++) {
			uint32_t x = steep ? (uint32_t)b : (uint32_t)a, y = steep ? (uint32_t)a : (uint32_t)b;
			unsigned char *p = m0.va + y * w.lofs[0] + x * bpp;

			if (!slant_hit(&s, a, b))
				continue;
			if (yuv) {
				*p = Y;
			} else {
				p[0] = (unsigned char)px;
				p[1] = (unsigned char)(px >> 8);
			}
		}
	}
	if (yuv) {
		int32_t a_lo = clamp_i(s.a0 + (s.a0 & 1), 0, s.amax), a_hi = clamp_i(s.a1 - (s.a1 & 1), 0, s.amax);

		for (a = a_lo, c = s.b0 * 4096; a <= a_hi; a += 2, c += 2 * step) {
			int32_t h2 = ((c >> 12) + s.t + 1) & ~1, l2 = ((c >> 12) - (s.t + 1) + 1) & ~1;

			if (l2 < 0) {
				l2 = 0;
				h2 = h2 < 0 ? 0 : (h2 > s.bmax ? s.bmax : h2);
			} else {
				if (l2 > s.bmax)
					l2 = s.bmax;
				if (h2 > s.bmax)
					h2 = s.bmax;
			}
			for (b = l2; b <= h2; b += 2) {
				uint32_t x = steep ? (uint32_t)b : (uint32_t)a, y = steep ? (uint32_t)a : (uint32_t)b;
				unsigned char *p = m1.va + (y / 2) * w.lofs[1] + (x & ~1u);

				if (!slant_hit(&s, a, b))
					continue;
				p[0] = cr;
				p[1] = cb;
			}
		}
		unmap(&m1);
	}
	unmap(&m0);
	return HD_OK;
}

/* ---- running a plan ---- */

static HD_RESULT run_plan(const struct plan *p)
{
	struct hd_gfx_win *in = NULL, *out = NULL;
	struct hd_gfx_age_job *age = NULL;
	unsigned int i = 0, n, k;
	HD_RESULT r = HD_OK;

	while (i < p->n && r == HD_OK) {
		const struct step *s = &p->s[i];

		switch (s->kind) {
		case ST_SCALE:
			for (n = 1; i + n < p->n && n < GFX_MAX_JOBS && p->s[i + n].kind == ST_SCALE; n++)
				;
			in = calloc(n, sizeof(*in));
			out = calloc(n, sizeof(*out));
			if (!in || !out) {
				r = HD_ERR_NOMEM;
			} else {
				for (k = 0; k < n; k++) {
					in[k] = p->s[i + k].in;
					out[k] = p->s[i + k].out;
				}
				r = hd_chip_gfx_scale(in, out, n);
			}
			free(in);
			free(out);
			in = out = NULL;
			i += n;
			break;
		case ST_AGE:
			for (n = 1; i + n < p->n && n < GFX_MAX_JOBS && p->s[i + n].kind == ST_AGE && p->s[i + n].op == s->op;
			     n++)
				;
			age = calloc(n, sizeof(*age));
			if (!age) {
				r = HD_ERR_NOMEM;
			} else {
				for (k = 0; k < n; k++)
					age[k] = p->s[i + k].age;
				r = hd_chip_gfx_age(s->op, age, n);
			}
			free(age);
			age = NULL;
			i += n;
			break;
		case ST_SLANT:
			r = cpu_slant(&s->line);
			i++;
			break;
		case ST_ARITH:
			cpu_arith(&s->arith);
			i++;
			break;
		case ST_MEMSET:
			r = cpu_memset(&s->rect);
			i++;
			break;
		case ST_CHIP:
#ifdef HDAL_GFX_CHIP_DRAW
			r = hd_chip_gfx_draw(&s->draw);
#else
			r = HD_ERR_NOT_SUPPORT;
#endif
			i++;
			break;
		}
	}
	return r;
}

/* one call: plan, run */
typedef HD_RESULT (*plan_fn)(struct plan *p, const void *a);

static HD_RESULT one(plan_fn f, const void *a)
{
	struct plan p = { 0 };
	HD_RESULT r;

	if (!a)
		return HD_ERR_ABORT;
	pthread_mutex_lock(&gfx_lock);
	if (!gfx_ready) {
		pthread_mutex_unlock(&gfx_lock);
		return HD_ERR_INIT;
	}
	r = f(&p, a);
	if (r == HD_OK)
		r = run_plan(&p);
	pthread_mutex_unlock(&gfx_lock);
	plan_free(&p);
	return r;
}

static HD_RESULT p_scale(struct plan *p, const void *a) { return plan_scale(p, a); }
static HD_RESULT p_rotate(struct plan *p, const void *a) { return plan_rotate(p, a); }
static HD_RESULT p_rect(struct plan *p, const void *a) { return plan_rect(p, a); }
static HD_RESULT p_line(struct plan *p, const void *a) { return plan_line(p, a); }
static HD_RESULT p_memset(struct plan *p, const void *a) { return plan_memset(p, a); }
static HD_RESULT p_arith(struct plan *p, const void *a) { return plan_arith(p, a); }

static HD_RESULT p_copy(struct plan *p, const void *v)
{
	const HD_GFX_COPY *a = v;

	/* alpha 1: blend by the source's alpha; the colour key is not used (as the vendor's) */
	return plan_copy(p, &a->src_img, &a->src_region, &a->dst_img, a->dst_pos.x, a->dst_pos.y, a->alpha == 1,
			 a->colorkey);
}

static HD_RESULT p_transform(struct plan *p, const void *v)
{
	const HD_GFX_COPY *a = v;	/* src_img, dst_img only (see hd_gfx_color_transform) */

	if (a->src_img.dim.w != a->dst_img.dim.w || a->src_img.dim.h != a->dst_img.dim.h)
		return HD_ERR_NG;
	return plan_copy(p, &a->src_img, &a->src_region, &a->dst_img, 0, 0, 0, 0);
}

/* ---- the API ---- */

HD_RESULT hd_gfx_init(VOID)
{
	HD_RESULT r = HD_OK;

	pthread_mutex_lock(&gfx_lock);
	if (!gfx_ready) {
		if (hd_chip_gfx_open() < 0)
			r = HD_ERR_SYS;
		else
			gfx_ready = 1;
	}
	pthread_mutex_unlock(&gfx_lock);
	return r;
}

HD_RESULT hd_gfx_uninit(VOID)
{
	pthread_mutex_lock(&gfx_lock);
	if (gfx_ready)
		hd_chip_gfx_close();
	gfx_ready = 0;
	pthread_mutex_unlock(&gfx_lock);
	return HD_OK;
}

HD_RESULT hd_gfx_scale(HD_GFX_SCALE *p_param)
{
	return one(p_scale, p_param);
}

HD_RESULT hd_gfx_copy(HD_GFX_COPY *p_param)
{
	return one(p_copy, p_param);
}

HD_RESULT hd_gfx_rotate(HD_GFX_ROTATE *p_param)
{
	return one(p_rotate, p_param);
}

HD_RESULT hd_gfx_draw_rect(HD_GFX_DRAW_RECT *p_param)
{
	return one(p_rect, p_param);
}

HD_RESULT hd_gfx_draw_line(HD_GFX_DRAW_LINE *p_param)
{
	return one(p_line, p_param);
}

HD_RESULT hd_gfx_memset(HD_GFX_DRAW_RECT *p_param)
{
	return one(p_memset, p_param);
}

HD_RESULT hd_gfx_arithmetic(HD_GFX_ARITHMETIC *p_param)
{
	if (!p_param)
		return HD_ERR_PARAM;
	return one(p_arith, p_param);
}

/* src_region of src_img to dst_img's corner (the vendor's NA51103 library: HD_OK, nothing done) */
HD_RESULT hd_gfx_crop_img(HD_GFX_IMG_BUF src_img, HD_IRECT src_region, HD_GFX_IMG_BUF dst_img)
{
	HD_GFX_COPY c;

	memset(&c, 0, sizeof(c));
	c.src_img = src_img;
	c.dst_img = dst_img;
	c.src_region = src_region;
	return one(p_copy, &c);
}

/* the whole picture into dst_img's format (same size); tmp buffer and lookup tables not needed */
HD_RESULT hd_gfx_color_transform(HD_GFX_COLOR_TRANSFORM *p_param)
{
	HD_GFX_COPY c;

	if (!p_param)
		return HD_ERR_ABORT;
	memset(&c, 0, sizeof(c));
	c.src_img = p_param->src_img;
	c.dst_img = p_param->dst_img;
	c.src_region.w = (INT32)p_param->src_img.dim.w;
	c.src_region.h = (INT32)p_param->src_img.dim.h;
	return one(p_transform, &c);
}

HD_RESULT hd_gfx_affine(HD_GFX_AFFINE *p_param)
{
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;	/* no engine on NA51103 */
}

/* n bytes between two physical addresses in HDAL memory, by the CPU */
void *hd_gfx_memcpy(UINTPTR dest, const UINTPTR src, size_t n)
{
	struct map d = { 0 }, s = { 0 };

	if (!dest || !src || !n || n > 0xffffffffu)
		return NULL;
	if (!map_plane(&d, dest, (UINT32)n) || !map_plane(&s, src, (UINT32)n)) {
		unmap(&d);
		return NULL;
	}
	memmove(d.va, s.va, n);
	unmap(&s);
	unmap(&d);
	return (void *)dest;
}

/* ---- job lists ---- */

static struct plan lists[GFX_MAX_LISTS];
static HD_RESULT list_err[GFX_MAX_LISTS];

static struct plan *list_of(HD_GFX_HANDLE h)
{
	if (h < 1 || h > GFX_MAX_LISTS || !lists[h - 1].used)
		return NULL;
	return &lists[h - 1];
}

HD_RESULT hd_gfx_begin_job(HD_GFX_HANDLE *p_handle)
{
	unsigned int i;

	if (!p_handle)
		return HD_ERR_ABORT;
	pthread_mutex_lock(&gfx_lock);
	for (i = 0; i < GFX_MAX_LISTS && lists[i].used; i++)
		;
	if (i == GFX_MAX_LISTS) {
		pthread_mutex_unlock(&gfx_lock);
		return HD_ERR_RESOURCE;
	}
	lists[i].used = 1;
	list_err[i] = HD_OK;
	*p_handle = i + 1;
	pthread_mutex_unlock(&gfx_lock);
	return HD_OK;
}

HD_RESULT hd_gfx_add_job(HD_GFX_HANDLE handle, HD_GFX_OP op, void *p_param)
{
	struct plan *p;
	HD_RESULT r;

	if (!p_param)
		return HD_ERR_ABORT;
	pthread_mutex_lock(&gfx_lock);
	if (!(p = list_of(handle))) {
		pthread_mutex_unlock(&gfx_lock);
		return HD_ERR_PARAM;
	}
	switch (op) {
	case HD_GFX_OP_COPY:
		r = p_copy(p, p_param);
		break;
	case HD_GFX_OP_SCALE:
		r = plan_scale(p, p_param);
		break;
	case HD_GFX_OP_ROTATE:
		r = plan_rotate(p, p_param);
		break;
	case HD_GFX_OP_DRAW_LINE:
		r = plan_line(p, p_param);
		break;
	case HD_GFX_OP_DRAW_RECT:
		r = plan_rect(p, p_param);
		break;
	case HD_GFX_OP_ARITHMETIC:
		r = plan_arith(p, p_param);
		break;
	case HD_GFX_OP_COLOR_TRANSFORM: {
		const HD_GFX_COLOR_TRANSFORM *t = p_param;
		HD_GFX_COPY c;

		memset(&c, 0, sizeof(c));
		c.src_img = t->src_img;
		c.dst_img = t->dst_img;
		c.src_region.w = (INT32)t->src_img.dim.w;
		c.src_region.h = (INT32)t->src_img.dim.h;
		r = p_transform(p, &c);
		break;
	}
	default:	/* CROP has no parameter structure, AFFINE no engine */
		r = HD_ERR_NOT_SUPPORT;
		break;
	}
	pthread_mutex_unlock(&gfx_lock);
	return r;
}

HD_RESULT hd_gfx_add_draw_line_list(HD_GFX_HANDLE handle, HD_GFX_DRAW_LINE param[], UINT32 num)
{
	UINT32 i;
	HD_RESULT r = HD_OK;

	if (!param)
		return HD_ERR_ABORT;
	for (i = 0; i < num && r == HD_OK; i++)
		r = hd_gfx_add_job(handle, HD_GFX_OP_DRAW_LINE, &param[i]);
	return r;
}

HD_RESULT hd_gfx_add_draw_rect_list(HD_GFX_HANDLE handle, HD_GFX_DRAW_RECT param[], UINT32 num)
{
	UINT32 i;
	HD_RESULT r = HD_OK;

	if (!param)
		return HD_ERR_ABORT;
	for (i = 0; i < num && r == HD_OK; i++)
		r = hd_gfx_add_job(handle, HD_GFX_OP_DRAW_RECT, &param[i]);
	return r;
}

HD_RESULT hd_gfx_end_job(HD_GFX_HANDLE handle)
{
	struct plan *p;
	HD_RESULT r;

	pthread_mutex_lock(&gfx_lock);
	if (!(p = list_of(handle))) {
		pthread_mutex_unlock(&gfx_lock);
		return HD_ERR_PARAM;
	}
	r = gfx_ready ? run_plan(p) : HD_ERR_INIT;
	plan_free(p);
	p->used = 0;
	pthread_mutex_unlock(&gfx_lock);
	return r;
}

HD_RESULT hd_gfx_cancel_job(HD_GFX_HANDLE handle)
{
	struct plan *p;

	pthread_mutex_lock(&gfx_lock);
	if (!(p = list_of(handle))) {
		pthread_mutex_unlock(&gfx_lock);
		return HD_ERR_PARAM;
	}
	plan_free(p);
	p->used = 0;
	pthread_mutex_unlock(&gfx_lock);
	return HD_OK;
}
