// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * NA51068: the 2D engines behind hd_gfx. NA51068 has no /dev/kflow_gfx:
 * user space programs the GM2D engine and the SSCA scaler itself, through
 * command lists /dev/gm2d runs (opennovatek drivers/na51068/docs/gm2d.md).
 * /dev/gm2d is mapped (0x6000 bytes: two 2048-word list buffers, their
 * counters, the GM2D's first register page); a list is (register, value)
 * pairs written into the buffer the counters name, its length stored, and
 * GM2D_START_BLOCK runs it and returns when the engine is done. The SSCA's
 * registers are written through the GM2D's list (0x1000 + n).
 *
 * The lists are the ones the NT9832x SDK's library (hd_gfx over libgm2d)
 * writes for the same calls, recorded with the open driver's list dump:
 *
 * - copy (ARGB8888 / ARGB1555, the GM2D converting between them): a blit,
 *   always blended by the source's alpha (source alpha, one minus source
 *   alpha: the SDK's library blends every copy), a colour key enabling
 *   the engine's source key;
 * - rotate (ARGB8888 / ARGB1555): a blit with the GM2D's rotation (90:
 *   its 3, 180: 2, 270: 1, MIRRORX: 4, MIRRORY: 5) and the destination of
 *   source pixel (0, 0) at the corner the rotation takes it to; the
 *   mirrors combined with a rotation are not supported (the SDK's
 *   neither);
 * - rectangles and straight lines (the shared planner's bars): filled
 *   rectangles, the colour as the engine's RGBA word (ARGB8888: the
 *   HDAL's colour turned; ARGB1555: the colour's low 16 bits taken as an
 *   ARGB1555 pixel, as the SDK's library does), blended over the target
 *   (one, one minus source alpha);
 * - scale (Y8, UYVY, ARGB8888, ARGB1555; 4:2:0 not: the engine takes a UV
 *   plane only right after its Y plane, the SDK's library refuses it too):
 *   one SSCA job, at most 1024 pixels wide (the SDK's library cuts wider
 *   pictures into stripes; not done here); the step registers as libgm2d
 *   computes them, low-pass taps chosen from the ratio by a table of our
 *   own that reproduces the SDK library's words at the ratios recorded.
 *
 * Differences from the SDK's library: the region of a rotation is used
 * (the SDK's rotates the whole source picture), hollow rectangles and
 * lines keep the shared planner's geometry (NA51103's: four bars, the
 * thickness honoured; the SDK draws a two-pixel outline and one-pixel
 * lines whatever the thickness), slanted ARGB8888 lines are refused (the
 * SDK's draws them), no stripes.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"
#include "kapi.h"
#include "na51103.h"
#include "kapi68.h"

#define G_SHARED_SIZE	0x5000
#define G_MAP_SIZE	(G_SHARED_SIZE + 0x1000)
#define G_WORDS		2048

static struct {
	int fd;
	volatile uint32_t *map;
} g = { -1, NULL };

/* the list being written */
static volatile uint32_t *cl;
static unsigned int cn;

static int gioctl(unsigned long cmd, unsigned long val)
{
	return hd_sys_ioctl_val(g.fd, cmd, val);
}

int hd_chip_gfx_open(void)
{
	unsigned char info[68];
	void *m;

	if (g.fd >= 0)
		return 0;
	g.fd = hd_sys_open("/dev/gm2d", O_RDWR);
	if (g.fd < 0)
		return -1;
	gioctl(K68_GM2D_GET_LIB_LOCK, K68_GM2D_LOCK_FIRE);
	m = hd_sys_mmap(G_MAP_SIZE, g.fd, 0);
	gioctl(K68_GM2D_REL_LIB_LOCK, K68_GM2D_LOCK_FIRE);
	if (!m) {
		hd_sys_close(g.fd);
		g.fd = -1;
		return -1;
	}
	g.map = m;
	/* the engines' limits, as the SDK's library asks them (not used: the API checks its own) */
	memset(info, 0, sizeof(info));
	gioctl(K68_GM2D_GET_HW_INFO, (unsigned long)(uintptr_t)info);
	gioctl(K68_SSCA_GET_HW_INFO, (unsigned long)(uintptr_t)info);
	return 0;
}

void hd_chip_gfx_close(void)
{
	if (g.map)
		hd_sys_munmap((void *)(uintptr_t)g.map, G_MAP_SIZE);
	g.map = NULL;
	if (g.fd >= 0)
		hd_sys_close(g.fd);
	g.fd = -1;
}

/* the GM2D's formats (target and source) */
static int gm2d_fmt(HD_VIDEO_PXLFMT f)
{
	switch ((UINT32)f) {
	case HD_VIDEO_PXLFMT_ARGB8888:
		return 3;
	case HD_VIDEO_PXLFMT_ARGB1555:
		return 5;
	}
	return -1;
}

static int ssca_fmt(HD_VIDEO_PXLFMT f)
{
	switch ((UINT32)f) {
	case HD_VIDEO_PXLFMT_Y8:
		return 0;
	case HD_VIDEO_PXLFMT_YUV422_ONE:
		return 2;
	case HD_VIDEO_PXLFMT_ARGB8888:
		return 7;
	case HD_VIDEO_PXLFMT_ARGB1555:
		return 8;
	}
	return -1;
}

int hd_chip_gfx_fmt_ok(int age, HD_VIDEO_PXLFMT f)
{
	return age ? gm2d_fmt(f) >= 0 : ssca_fmt(f) >= 0;
}

/* ---- lists ---- */

/*
 * Takes the library lock (other processes share the command buffers) and
 * picks the buffer to prepare; HD_ERR_SYS if the lock was not taken (a
 * signal while another process holds it): nothing may be written then.
 */
static HD_RESULT cl_begin(void)
{
	volatile uint32_t *sw = g.map + 0x4004 / 4;	/* the buffer the user prepares */

	if (gioctl(K68_GM2D_GET_LIB_LOCK, K68_GM2D_LOCK_FIRE) < 0) {
		HDAL_ERR("GM2D_GET_LIB_LOCK: %s", strerror(errno));
		return HD_ERR_SYS;
	}
	cl = g.map + (*sw & 1) * G_WORDS;
	cn = 0;
	return HD_OK;
}

static void put(uint32_t reg, uint32_t val)
{
	if (cn + 2 > G_WORDS)
		return;
	cl[cn++] = reg;
	cl[cn++] = val;
}

/* runs the list (the SSCA's clock on first for a scale, as the SDK's library) */
static HD_RESULT cl_run(int ssca)
{
	volatile uint32_t *ready = g.map + 0x4008 / 4;
	int r;

	*ready = cn;
	if (ssca)
		gioctl(K68_SSCA_SET_HW_CLK, 0);
	r = gioctl(K68_GM2D_START_BLOCK, 0);
	if (gioctl(K68_SSCA_GET_CLK_GATING, 0) == 1)
		gioctl(K68_SSCA_DIS_HW_CLK, 0);
	gioctl(K68_GM2D_REL_LIB_LOCK, K68_GM2D_LOCK_FIRE);
	if (r < 0) {
		HDAL_ERR("GM2D_START_BLOCK: %s", strerror(errno));
		return HD_ERR_NG;
	}
	return HD_OK;
}

#define WAIT_GM2D	0x80000000u
#define WAIT_SSCA	0x40000000u
#define NOP		0x080u
#define SSCA(r)		(0x1000u + (r))

/* the target: the whole destination picture (as the SDK's library) */
static void target(const struct hd_gfx_win *d)
{
	put(WAIT_GM2D | NOP, 0);
	put(0x08, (uint32_t)d->addr[0]);
	put(0x0c, d->lofs[0]);
	put(0x10, d->h << 16 | d->w);
	put(0x00, 0x80000000u | (uint32_t)gm2d_fmt(d->fmt));
	put(0x18, 0);
	put(0x1c, d->h << 16 | d->w);
}

/* a fill colour as the engine's RGBA word */
static uint32_t rgba(HD_VIDEO_PXLFMT f, UINT32 c)
{
	uint32_t p, r, g5, b, a;

	if (f == HD_VIDEO_PXLFMT_ARGB8888)
		return c << 8 | c >> 24;
	p = c & 0xffff;		/* an ARGB1555 pixel */
	a = p & 0x8000 ? 0xff : 0;
	r = (p >> 10 & 0x1f) << 3;
	g5 = (p >> 5 & 0x1f) << 3;
	b = (p & 0x1f) << 3;
	return r << 24 | g5 << 16 | b << 8 | a;
}

/* copies, rotations, rectangles and lines all come as whole drawings (hd_chip_gfx_draw) */
HD_RESULT hd_chip_gfx_age(enum hd_gfx_age_op op, const struct hd_gfx_age_job *j, unsigned int n)
{
	(void)op;
	(void)j;
	(void)n;
	return HD_ERR_NOT_SUPPORT;
}

/* ---- copies, rotations, rectangles and lines, as the SDK's library draws them ---- */

/*
 * The SDK's library (over libgm2d) draws these on the whole destination
 * picture, its lists recorded with open_gm2d's dump (SP/hdal3/n68/re/
 * sdk-gm2d-lists-gn.txt, run g5 on qemu-bench qb-gn):
 *  - a rotation blits the whole source picture (the region is not used),
 *    source alpha over the destination, source pixel (0, 0) at the corner
 *    the rotation takes it to from the destination position;
 *  - a solid rectangle: one fill, copied when the colour is opaque (blend
 *    ZERO / ONE), else one minus source alpha over the destination;
 *  - a hollow rectangle: a two-pixel outline whatever the thickness, the
 *    eight one-pixel lines left, bottom, top, right of the rectangle then
 *    of the one inside it, copied;
 *  - a copy: one blit of the source region to the destination position,
 *    source alpha over the destination (always), a non-zero colour key the
 *    engine's source key, the target described twice when alpha is 1;
 *  - a line: one one-pixel line from end to end, the thickness not used,
 *    the destination times the source's alpha when the colour is opaque
 *    (blend 5 / 2), else one minus it (6 / 2).
 */
static int opaque(HD_VIDEO_PXLFMT f, UINT32 c)
{
	return f == HD_VIDEO_PXLFMT_ARGB8888 ? (c >> 24) == 0xff : (c & 0x8000) != 0;
}

static uint32_t yx(INT32 x, INT32 y)
{
	return (uint32_t)(y & 0xffff) << 16 | (uint32_t)(x & 0xffff);
}

static void line(INT32 x0, INT32 y0, INT32 x1, INT32 y1)
{
	put(0x24, yx(x0, y0));
	put(0x28, yx(x1, y1));
	put(WAIT_GM2D | 0x20, 1);
}

HD_RESULT hd_chip_gfx_draw_check(const struct hd_gfx_draw *d)
{
	if (d->op != HD_GFX_DOP_ROTATE)
		return HD_OK;	/* the formats: the API's checks (-10, as the SDK's) */
	/* the SDK's: HD_ERR_ABORT for a rotation its engine has not */
	if (gm2d_fmt(d->src.fmt) < 0 || gm2d_fmt(d->dst.fmt) < 0 || d->rot_mode == 0 || d->rot_mode == 5 ||
	    d->rot_mode == 7)
		return HD_ERR_ABORT;
	return HD_OK;
}

HD_RESULT hd_chip_gfx_draw(const struct hd_gfx_draw *d)
{
	const struct hd_gfx_win *t = &d->dst;
	INT32 x = d->x0, y = d->y0, x1, y1;
	uint32_t xy, rot;
	int k;

	if (!g.map)
		return HD_ERR_INIT;
	if (gm2d_fmt(t->fmt) < 0)
		return HD_ERR_NG;
	if (cl_begin() != HD_OK)
		return HD_ERR_SYS;
	target(t);
	switch (d->op) {
	case HD_GFX_DOP_COPY:
		/* the SDK's: with alpha 1 the target is described twice; a key enables the source key */
		if (d->blend)
			target(t);
		if (d->color)
			put(0x40, d->color & 0xffffff);
		put(0x3c, d->src.lofs[0]);
		put(0x144, 0);
		put(0x04, 0x00060005);
		put(0x34, (uint32_t)d->src.addr[0]);
		put(0x38, d->src.h << 16 | d->src.w);
		put(0x48, yx(x, y));
		put(0x4c, d->src.h << 16 | d->src.w);
		put(0x54, 0x4000);
		put(0x50, 0x4000);
		put(WAIT_GM2D | 0x30, 0x80000000u | (uint32_t)gm2d_fmt(d->src.fmt) | (d->color ? 0x08000000u : 0));
		break;
	case HD_GFX_DOP_ROTATE: {
		INT32 sw = (INT32)d->src.w, sh = (INT32)d->src.h;

		switch (d->rot_mode) {
		case 1: rot = 3; xy = yx(x + sh - 1, y); break;			/* 90 */
		case 2: rot = 2; xy = yx(x + sw - 1, y + sh - 1); break;	/* 180 */
		case 3: rot = 1; xy = yx(x, y + sw - 1); break;			/* 270 */
		case 4: rot = 5; xy = yx(x, y + sh - 1); break;			/* MIRRORY */
		case 6: rot = 4; xy = yx(x + sw - 1, y); break;			/* MIRRORX */
		default:
			gioctl(K68_GM2D_REL_LIB_LOCK, K68_GM2D_LOCK_FIRE);
			return HD_ERR_ABORT;
		}
		put(0x3c, d->src.lofs[0]);
		put(0x144, 0);
		put(0x04, 0x00060005);
		put(0x34, (uint32_t)d->src.addr[0]);
		put(0x38, d->src.h << 16 | d->src.w);
		put(0x48, xy);
		put(WAIT_GM2D | 0x30, 0x80000000u | (uint32_t)gm2d_fmt(d->src.fmt) | rot << 20);
		break;
	}
	case HD_GFX_DOP_RECT:
		x1 = x + (INT32)d->w - 1;
		y1 = y + (INT32)d->h - 1;
		put(0x2c, rgba(t->fmt, d->color));
		if (!d->hollow) {
			put(0x04, opaque(t->fmt, d->color) ? 0x00010002 : 0x00060002);
			put(0x24, yx(x, y));
			put(0x28, yx(x1, y1));
			put(WAIT_GM2D | 0x20, 2);
			break;
		}
		put(0x04, 0x00010002);
		for (k = 0; k < 2; k++) {
			line(x + k, y + k, x + k, y1 - k);		/* left */
			line(x + k, y1 - k, x1 - k, y1 - k);		/* bottom */
			line(x + k, y + k, x1 - k, y + k);		/* top */
			line(x1 - k, y + k, x1 - k, y1 - k);		/* right */
		}
		break;
	case HD_GFX_DOP_LINE:
		put(0x2c, rgba(t->fmt, d->color));
		put(0x04, opaque(t->fmt, d->color) ? 0x00050002 : 0x00060002);
		line(x, y, d->x1, d->y1);
		break;
	}
	put(WAIT_GM2D | WAIT_SSCA | NOP, 0);
	return cl_run(0);
}

/* ---- the SSCA ---- */

/* low-pass taps for a down ratio (in / out), ours; up: the near-identity filter */
static void taps(UINT32 in, UINT32 out, uint32_t *c, uint32_t *ext, uint32_t *ext2)
{
	uint64_t r = ((uint64_t)in << 8) / out;		/* the ratio, x256 */

	*ext = *ext2 = 0;
	if (r <= 294)				/* up to 1.15 */
		*c = 0x003a0003;
	else if (r <= 371)			/* 1.45 */
		*c = 0x00320007;
	else if (r <= 460)			/* 1.8 */
		*c = 0x002a000b;
	else if (r <= 640) {			/* 2.5 */
		*c = 0x0020000f;
		*ext = 0x00040000;
	} else {
		*c = 0x001a000f;
		*ext = 0x00040000;
		*ext2 = 0x00010000;
	}
}

static HD_RESULT ssca_job(const struct hd_gfx_win *in, const struct hd_gfx_win *out)
{
	uint64_t h = ((uint64_t)(in->w - 1) << 16) / (out->w > 1 ? out->w - 1 : 1);
	uint64_t v = ((uint64_t)(in->h - 1) << 16) / (out->h > 1 ? out->h - 1 : 1);
	uint32_t ctl = 0, f, hc, he, he2, vc, ve, ve2;

	(void)ve2;

	if (out->w > in->w)
		ctl |= 1;
	else if (h >> 16)
		ctl |= (uint32_t)((h >> 16) - 1) << 2;
	if (out->h > in->h)
		ctl |= 2;
	else if (v >> 16)
		ctl |= (uint32_t)((v >> 16) - 1) << 7;
	f = (uint32_t)(h & 0xffff) | (uint32_t)(v & 0xffff) << 16;
	taps(in->w, out->w, &hc, &he, &he2);
	taps(in->h, out->h, &vc, &ve, &ve2);
	if (cl_begin() != HD_OK)
		return HD_ERR_SYS;
	put(WAIT_SSCA | NOP, 0);
	put(SSCA(0x04), 0x3ff01000u | (uint32_t)ssca_fmt(out->fmt) << 4 | (uint32_t)ssca_fmt(in->fmt));
	put(SSCA(0x08), 0);
	put(SSCA(0x0c), 0);
	put(SSCA(0x10), 0);
	put(SSCA(0x14), 0);
	put(SSCA(0x18), 0);
	put(SSCA(0x1c), in->w);
	put(SSCA(0x20), in->h << 16 | in->w);
	put(SSCA(0x24), 0);
	put(SSCA(0x28), in->lofs[0]);
	put(SSCA(0x2c), (uint32_t)in->addr[0]);
	put(SSCA(0x30), 0);
	put(SSCA(0x34), ctl);
	put(SSCA(0x38), f);
	put(SSCA(0x3c), he);
	put(SSCA(0x40), hc);
	put(SSCA(0x44), he2);
	put(SSCA(0x48), vc);
	put(SSCA(0x4c), 0xa0000000u | ve);
	put(SSCA(0x50), hc);
	put(SSCA(0x54), he2);
	put(SSCA(0x58), vc);
	put(SSCA(0x5c), 0xff80);
	put(SSCA(0x60), 0xffffffff);
	put(SSCA(0x64), out->h << 16 | out->w);
	put(SSCA(0x68), 0xff00ff00);
	put(SSCA(0x6c), 0x0000ff00);
	put(SSCA(0x70), out->lofs[0]);
	put(SSCA(0x74), (uint32_t)out->addr[0]);
	put(SSCA(0x78), 0);
	put(SSCA(0x7c), 0);
	put(SSCA(0x80), he);
	put(SSCA(0x84), hc);
	put(SSCA(0x88), he2);
	put(SSCA(0x8c), vc);
	put(SSCA(0x90), 0xffffffff);
	put(SSCA(0x94), 0x00100000);
	put(SSCA(0x00), 2);
	put(WAIT_GM2D | WAIT_SSCA | NOP, 0);
	return cl_run(1);
}

HD_RESULT hd_chip_gfx_scale(const struct hd_gfx_win *in, const struct hd_gfx_win *out, unsigned int n)
{
	unsigned int i;
	HD_RESULT r = HD_OK;

	if (!g.map)
		return HD_ERR_INIT;
	for (i = 0; i < n && r == HD_OK; i++) {
		if (ssca_fmt(in[i].fmt) < 0 || ssca_fmt(out[i].fmt) < 0)
			return HD_ERR_NG;
		if (in[i].w > 1024 || out[i].w > 1024 || in[i].w < 2 || in[i].h < 2 || out[i].w < 2 || out[i].h < 2)
			return HD_ERR_NOT_SUPPORT;
		r = ssca_job(&in[i], &out[i]);
	}
	return r;
}
