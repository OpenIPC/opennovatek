// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * hdal-gfx: the hd_gfx_* calls one by one on small pictures in pool
 * blocks, every result and every destination picture printed, so that a
 * host script can check them against pictures it computes itself, and
 * two HDAL libraries can be compared call by call on one board.
 *
 *   hdal-gfx [-i] [-l] [TEST...]
 *
 *   -i   lay the memory pools first (as a board's module_init does)
 *   -l   list the tests
 *   TEST the tests to run (default: all); a prefix runs all its tests
 *
 * Output: "R <test> = <result>" for every call, then for a picture
 * "=== gfx <test> fmt <pxlfmt> <w>x<h> <bytes> crc <crc32>" and its bytes base64 on
 * lines starting "B ". Sources are filled with gfx_pattern(seed) (byte k
 * of a buffer: (k * 7 + (k >> 7) * 13 + seed) & 0xff; ARGB8888 alphas
 * 0xff, ARGB1555 alpha bits set unless the test says), destinations with
 * another seed, so the host can make them again.
 *
 * Only the public API is used; built with -DVENDOR_HDAL it leaves out
 * what Novatek's NA51103 library does not export (job lists, colour
 * transform, memcpy, affine).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "hdal.h"
#include "hdal-base.h"

#define KB	1024u
#define R(what, r, fmt, ...)	printf("R %-24s = %d" fmt "\n", what, (int)(r), ##__VA_ARGS__)

#define FMT_Y8		HD_VIDEO_PXLFMT_Y8
#define FMT_420		HD_VIDEO_PXLFMT_YUV420
#define FMT_UYVY	HD_VIDEO_PXLFMT_YUV422_ONE
#define FMT_8888	HD_VIDEO_PXLFMT_ARGB8888
#define FMT_1555	HD_VIDEO_PXLFMT_ARGB1555

#define SW	96	/* source pictures */
#define SH	64
#define DW	96	/* destination pictures */
#define DH	72
#define BUF	(128 * KB)


static int init_pools(void)
{
	HD_COMMON_MEM_INIT_CONFIG cfg;
	struct nvtmem_hdal_base hb;
	HD_RESULT r;
	int fd;

	memset(&hb, 0, sizeof(hb));
	fd = open("/dev/nvtmem0", O_RDWR);
	if (fd < 0 || hdal_base_ioctl(fd, &hb) < 0) {
		printf("hdal-gfx: no HDAL memory base: %s\n", strerror(errno));
		return -1;
	}
	close(fd);
	memset(&cfg, 0, sizeof(cfg));
	cfg.pool_info[0].type = HD_COMMON_MEM_COMMON_POOL;
	cfg.pool_info[0].blk_size = BUF;
	cfg.pool_info[0].blk_cnt = 8;
	cfg.pool_info[0].ddr_id = DDR_ID0;
	cfg.pool_info[0].start_addr = hb.base[0];
	r = hd_common_mem_init(&cfg);
	R("hd_common_mem_init", r, "");
	return r == HD_OK ? 0 : -1;
}

struct buf {
	HD_COMMON_MEM_VB_BLK blk;
	UINTPTR pa;
	unsigned char *va;
};

static struct buf bsrc, bsrc2, bdst;

static int get_buf(struct buf *b)
{
	b->blk = hd_common_mem_get_block(HD_COMMON_MEM_COMMON_POOL, BUF, DDR_ID0);
	if (b->blk == HD_COMMON_MEM_VB_INVALID_BLK)
		return -1;
	b->pa = hd_common_mem_blk2pa(b->blk);
	b->va = hd_common_mem_mmap(HD_COMMON_MEM_MEM_TYPE_NONCACHE, b->pa, BUF);
	return b->va ? 0 : -1;
}

static unsigned int bpp_x8(HD_VIDEO_PXLFMT f)	/* bits per pixel of plane 0 */
{
	switch ((unsigned int)f) {
	case FMT_Y8:
	case FMT_420:
		return 8;
	case FMT_UYVY:
	case FMT_1555:
		return 16;
	default:
		return 32;
	}
}

static unsigned int pic_size(HD_VIDEO_PXLFMT f, unsigned int w, unsigned int h)
{
	unsigned int s = w * h * bpp_x8(f) / 8;

	return f == FMT_420 ? s * 3 / 2 : s;
}

/* a picture in buffer b: packed lines, a 4:2:0 UV plane right after Y */
static void img(HD_GFX_IMG_BUF *i, struct buf *b, HD_VIDEO_PXLFMT f, unsigned int w, unsigned int h)
{
	memset(i, 0, sizeof(*i));
	i->dim.w = w;
	i->dim.h = h;
	i->format = f;
	i->p_phy_addr[0] = b->pa;
	i->lineoffset[0] = w * bpp_x8(f) / 8;
	if (f == FMT_420) {
		i->p_phy_addr[1] = b->pa + w * h;
		i->lineoffset[1] = w;
	}
	i->ddr_id = DDR_ID0;
}

static void fill(struct buf *b, HD_VIDEO_PXLFMT f, unsigned int w, unsigned int h, unsigned int seed, int alpha)
{
	unsigned int n = pic_size(f, w, h), k;

	for (k = 0; k < n; k++)
		b->va[k] = (unsigned char)(k * 7 + (k >> 7) * 13 + seed);
	if (f == FMT_8888 && alpha)
		for (k = 3; k < n; k += 4)
			b->va[k] = 0xff;
	if (f == FMT_1555 && alpha)
		for (k = 1; k < n; k += 2)
			b->va[k] |= 0x80;
}

static void dump(const char *name, struct buf *b, HD_VIDEO_PXLFMT f, unsigned int w, unsigned int h, unsigned int n)
{
	static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	char line[80];
	unsigned int i, l = 0;

	unsigned int crc = 0xffffffffu, k;

	if (!n)
		n = pic_size(f, w, h);
	for (i = 0; i < n; i++)
		for (crc ^= b->va[i], k = 0; k < 8; k++)
			crc = crc >> 1 ^ (0xedb88320u & -(crc & 1));
	printf("=== gfx %s fmt %08x %ux%u %u crc %08x\n", name, (unsigned int)f, w, h, n, ~crc);
	for (i = 0; i < n; i += 3) {
		unsigned int v = b->va[i] << 16 | (i + 1 < n ? b->va[i + 1] << 8 : 0) | (i + 2 < n ? b->va[i + 2] : 0);

		line[l++] = t[v >> 18];
		line[l++] = t[(v >> 12) & 63];
		line[l++] = i + 1 < n ? t[(v >> 6) & 63] : '=';
		line[l++] = i + 2 < n ? t[v & 63] : '=';
		if (l == 76 || i + 3 >= n) {
			line[l] = 0;
			printf("B %s\n", line);
			l = 0;
		}
	}
	printf("=== end\n");
}

#define SRC_SEED	0x11
#define SRC2_SEED	0x5a
#define DST_SEED	0x80

/* ---- the tests ---- */

struct scale_case {
	const char *name;
	HD_VIDEO_PXLFMT f;
	HD_IRECT sr, dr;
};

static const struct scale_case scales[] = {
	{ "scale-420-down", FMT_420, { 0, 0, SW, SH }, { 16, 16, 48, 32 } },
	{ "scale-420-up", FMT_420, { 8, 8, 48, 32 }, { 8, 8, 80, 56 } },
	{ "scale-y8", FMT_Y8, { 4, 2, 64, 40 }, { 6, 4, 40, 64 } },
	{ "scale-uyvy", FMT_UYVY, { 0, 0, SW, SH }, { 10, 6, 72, 40 } },
	{ "scale-8888", FMT_8888, { 8, 4, 40, 32 }, { 4, 4, 88, 60 } },
	{ "scale-1555", FMT_1555, { 0, 0, SW, SH }, { 2, 2, 32, 30 } },
};

static void t_scale(const struct scale_case *c)
{
	HD_GFX_SCALE s;
	HD_RESULT r;

	fill(&bsrc, c->f, SW, SH, SRC_SEED, 1);
	fill(&bdst, c->f, DW, DH, DST_SEED, 1);
	memset(&s, 0, sizeof(s));
	img(&s.src_img, &bsrc, c->f, SW, SH);
	img(&s.dst_img, &bdst, c->f, DW, DH);
	s.src_region = c->sr;
	s.dst_region = c->dr;
	s.quality = HD_GFX_SCALE_QUALITY_BILINEAR;
	r = hd_gfx_scale(&s);
	R(c->name, r, "");
	dump(c->name, &bdst, c->f, DW, DH, 0);
}

struct copy_case {
	const char *name;
	HD_VIDEO_PXLFMT sf, df;
	HD_IRECT sr;
	HD_IPOINT pos;
	UINT32 colorkey, alpha;
	int salpha;
};

static const struct copy_case copies[] = {
	{ "copy-8888", FMT_8888, FMT_8888, { 4, 4, 40, 30 }, { 20, 10 }, 0, 0, 1 },
	{ "copy-1555", FMT_1555, FMT_1555, { 6, 2, 50, 40 }, { 30, 20 }, 0, 0, 1 },
	{ "copy-420", FMT_420, FMT_420, { 8, 4, 48, 32 }, { 16, 24 }, 0, 0, 1 },
	{ "copy-y8", FMT_Y8, FMT_Y8, { 3, 5, 61, 33 }, { 7, 9 }, 0, 0, 1 },
	{ "copy-8888-420", FMT_8888, FMT_420, { 0, 0, 64, 48 }, { 8, 8 }, 0, 0, 1 },
	{ "copy-1555-420", FMT_1555, FMT_420, { 0, 0, 64, 48 }, { 16, 16 }, 0, 0, 1 },
	{ "copy-420-8888", FMT_420, FMT_8888, { 0, 0, 64, 48 }, { 8, 8 }, 0, 0, 1 },
	{ "copy-1555-blend", FMT_1555, FMT_420, { 0, 0, 64, 48 }, { 16, 16 }, 0, 1, 0 },
	{ "copy-8888-blend", FMT_8888, FMT_8888, { 0, 0, 64, 48 }, { 4, 4 }, 0, 1, 0 },
	{ "copy-8888-key", FMT_8888, FMT_8888, { 0, 0, 64, 48 }, { 4, 4 }, 0xff112233, 0, 1 },
	{ "copy-uyvy-420", FMT_UYVY, FMT_420, { 0, 0, 64, 48 }, { 8, 8 }, 0, 0, 1 },
};

static void t_copy(const struct copy_case *c)
{
	HD_GFX_COPY p;
	HD_RESULT r;

	fill(&bsrc, c->sf, SW, SH, SRC_SEED, c->salpha);
	fill(&bdst, c->df, DW, DH, DST_SEED, 1);
	memset(&p, 0, sizeof(p));
	img(&p.src_img, &bsrc, c->sf, SW, SH);
	img(&p.dst_img, &bdst, c->df, DW, DH);
	p.src_region = c->sr;
	p.dst_pos = c->pos;
	p.colorkey = c->colorkey;
	p.alpha = c->alpha;
	r = hd_gfx_copy(&p);
	R(c->name, r, "");
	dump(c->name, &bdst, c->df, DW, DH, 0);
}

struct rot_case {
	const char *name;
	HD_VIDEO_PXLFMT f;
	UINT32 angle;
	HD_IRECT sr;
	HD_IPOINT pos;
};

static const struct rot_case rots[] = {
	{ "rot-8888-90", FMT_8888, HD_VIDEO_DIR_ROTATE_90, { 4, 2, 40, 24 }, { 8, 8 } },
	{ "rot-8888-180", FMT_8888, HD_VIDEO_DIR_ROTATE_180, { 4, 2, 40, 24 }, { 8, 8 } },
	{ "rot-8888-270", FMT_8888, HD_VIDEO_DIR_ROTATE_270, { 4, 2, 40, 24 }, { 8, 8 } },
	{ "rot-8888-my", FMT_8888, HD_VIDEO_DIR_MIRRORY, { 4, 2, 40, 24 }, { 8, 8 } },
	{ "rot-8888-mx", FMT_8888, HD_VIDEO_DIR_MIRRORX, { 4, 2, 40, 24 }, { 8, 8 } },
	{ "rot-8888-my90", FMT_8888, HD_VIDEO_DIR_MIRRORY | HD_VIDEO_DIR_ROTATE_90, { 4, 2, 40, 24 }, { 8, 8 } },
	{ "rot-8888-my270", FMT_8888, HD_VIDEO_DIR_MIRRORY | HD_VIDEO_DIR_ROTATE_270, { 4, 2, 40, 24 }, { 8, 8 } },
	{ "rot-1555-90", FMT_1555, HD_VIDEO_DIR_ROTATE_90, { 0, 0, 48, 32 }, { 10, 6 } },
	{ "rot-y8-270", FMT_Y8, HD_VIDEO_DIR_ROTATE_270, { 2, 2, 56, 40 }, { 4, 4 } },
	{ "rot-420-90", FMT_420, HD_VIDEO_DIR_ROTATE_90, { 0, 0, 64, 48 }, { 8, 8 } },
	{ "rot-420-180", FMT_420, HD_VIDEO_DIR_ROTATE_180, { 8, 8, 64, 48 }, { 16, 16 } },
	{ "rot-8888-0", FMT_8888, HD_VIDEO_DIR_NONE, { 4, 2, 40, 24 }, { 8, 8 } },
	/* another region and place: what a rotation takes from its source */
	{ "rot-8888-90-r2", FMT_8888, HD_VIDEO_DIR_ROTATE_90, { 10, 6, 30, 20 }, { 4, 4 } },
	{ "rot-1555-180-r2", FMT_1555, HD_VIDEO_DIR_ROTATE_180, { 12, 8, 40, 30 }, { 20, 2 } },
};

static void t_rot(const struct rot_case *c)
{
	HD_GFX_ROTATE p;
	HD_RESULT r;

	fill(&bsrc, c->f, SW, SH, SRC_SEED, 1);
	fill(&bdst, c->f, DW, DH, DST_SEED, 1);
	memset(&p, 0, sizeof(p));
	img(&p.src_img, &bsrc, c->f, SW, SH);
	img(&p.dst_img, &bdst, c->f, DW, DH);
	p.src_region = c->sr;
	p.dst_pos = c->pos;
	p.angle = c->angle;
	r = hd_gfx_rotate(&p);
	R(c->name, r, "");
	dump(c->name, &bdst, c->f, DW, DH, 0);
}

struct rect_case {
	const char *name;
	HD_VIDEO_PXLFMT f;
	UINT32 color;
	HD_IRECT rect;
	HD_GFX_RECT_TYPE type;
	UINT32 thick;
};

static const struct rect_case rects[] = {
	{ "rect-420-solid", FMT_420, 0xffff0000, { 10, 10, 30, 20 }, HD_GFX_RECT_SOLID, 0 },
	{ "rect-420-hollow", FMT_420, 0xff00ff00, { 12, 8, 60, 40 }, HD_GFX_RECT_HOLLOW, 4 },
	{ "rect-8888-solid", FMT_8888, 0x80123456, { 5, 7, 41, 23 }, HD_GFX_RECT_SOLID, 0 },
	{ "rect-8888-hollow", FMT_8888, 0xff0000ff, { 3, 3, 70, 50 }, HD_GFX_RECT_HOLLOW, 3 },
	{ "rect-1555-solid", FMT_1555, 0x011f1f00, { 9, 1, 33, 17 }, HD_GFX_RECT_SOLID, 0 },
	{ "rect-1555-hollow", FMT_1555, 0x00001f01, { 20, 20, 50, 30 }, HD_GFX_RECT_HOLLOW, 2 },
	{ "rect-420-odd", FMT_420, 0xff808080, { 11, 13, 31, 21 }, HD_GFX_RECT_SOLID, 0 },
	/* opaque and half-transparent colours, other thicknesses (how a fill blends, the outline) */
	{ "rect-8888-opaque", FMT_8888, 0xff123456, { 6, 4, 30, 20 }, HD_GFX_RECT_SOLID, 0 },
	{ "rect-1555-opaque", FMT_1555, 0x0000fc1f, { 10, 12, 40, 16 }, HD_GFX_RECT_SOLID, 0 },
	{ "rect-8888-hollow1", FMT_8888, 0x80ff0000, { 8, 6, 40, 30 }, HD_GFX_RECT_HOLLOW, 1 },
	{ "rect-1555-hollow5", FMT_1555, 0x000083e0, { 4, 4, 60, 40 }, HD_GFX_RECT_HOLLOW, 5 },
};

static void t_rect(const struct rect_case *c)
{
	HD_GFX_DRAW_RECT p;
	HD_RESULT r;

	fill(&bdst, c->f, DW, DH, DST_SEED, 1);
	memset(&p, 0, sizeof(p));
	img(&p.dst_img, &bdst, c->f, DW, DH);
	p.color = c->color;
	p.rect = c->rect;
	p.type = c->type;
	p.thickness = c->thick;
	r = hd_gfx_draw_rect(&p);
	R(c->name, r, "");
	dump(c->name, &bdst, c->f, DW, DH, 0);
}

struct line_case {
	const char *name;
	HD_VIDEO_PXLFMT f;
	UINT32 color;
	HD_UPOINT a, b;
	UINT32 thick;
};

static const struct line_case lines[] = {
	{ "line-420-h", FMT_420, 0xffff0000, { 10, 20 }, { 80, 20 }, 2 },
	{ "line-8888-v", FMT_8888, 0xff00ff00, { 30, 4 }, { 30, 60 }, 3 },
	{ "line-1555-h", FMT_1555, 0x011f0000, { 4, 40 }, { 90, 40 }, 4 },
	{ "line-420-slant", FMT_420, 0xff0000ff, { 6, 4 }, { 70, 50 }, 2 },
	{ "line-1555-slant", FMT_1555, 0x01001f1f, { 80, 6 }, { 10, 60 }, 1 },
	{ "line-8888-slant", FMT_8888, 0xffffffff, { 4, 4 }, { 60, 40 }, 1 },
	{ "line-420-back", FMT_420, 0xffffff00, { 80, 30 }, { 10, 30 }, 2 },
	/* a half-transparent ARGB8888 line, an opaque ARGB1555 one (how a line blends) */
	{ "line-8888-semi", FMT_8888, 0x8000ff00, { 70, 10 }, { 20, 50 }, 1 },
	{ "line-1555-opaque", FMT_1555, 0x0000801f, { 6, 30 }, { 88, 30 }, 2 },
};

static void t_line(const struct line_case *c)
{
	HD_GFX_DRAW_LINE p;
	HD_RESULT r;

	fill(&bdst, c->f, DW, DH, DST_SEED, 1);
	memset(&p, 0, sizeof(p));
	img(&p.dst_img, &bdst, c->f, DW, DH);
	p.color = c->color;
	p.start = c->a;
	p.end = c->b;
	p.thickness = c->thick;
	r = hd_gfx_draw_line(&p);
	R(c->name, r, "");
	dump(c->name, &bdst, c->f, DW, DH, 0);
}

static void t_arith(const char *name, HD_GFX_ARITH_OP op, UINT32 bits)
{
	static unsigned char a[256], b[256], o[256];
	HD_GFX_ARITHMETIC p;
	HD_RESULT r;
	unsigned int k;
	struct buf ob = { 0, 0, o };

	for (k = 0; k < sizeof(a); k++) {
		a[k] = (unsigned char)(k * 7 + 3);
		b[k] = (unsigned char)(k * 13 + 100);
	}
	memset(o, 0xee, sizeof(o));
	memset(&p, 0, sizeof(p));
	p.p_op1 = (UINTPTR)a;
	p.p_op2 = (UINTPTR)b;
	p.p_out = (UINTPTR)o;
	p.size = bits == 16 ? 100 : 200;
	p.operation = op;
	p.bits = bits;
	r = hd_gfx_arithmetic(&p);
	R(name, r, "");
	dump(name, &ob, FMT_Y8, 256, 1, 256);
}

/* calls that must fail: the vendor's answers */
static void t_errors(void)
{
	HD_GFX_SCALE s;
	HD_GFX_COPY c;
	HD_GFX_ROTATE o;
	HD_GFX_DRAW_RECT d;
	HD_GFX_DRAW_LINE l;
	HD_GFX_ARITHMETIC a;

	memset(&s, 0, sizeof(s));
	img(&s.src_img, &bsrc, FMT_420, SW, SH);
	img(&s.dst_img, &bdst, FMT_420, DW, DH);
	s.src_region = (HD_IRECT){ 0, 0, SW, SH };
	s.dst_region = (HD_IRECT){ 0, 0, 4, 2 };
	R("err-scale-ratio", hd_gfx_scale(&s), "");
	s.dst_region = (HD_IRECT){ 60, 0, 48, 32 };
	R("err-scale-outside", hd_gfx_scale(&s), "");
	s.dst_region = (HD_IRECT){ 0, 0, 48, 32 };
	s.dst_img.format = HD_VIDEO_PXLFMT_RGB565;
	R("err-scale-fmt", hd_gfx_scale(&s), "");
	s.dst_img.format = FMT_420;
	s.dst_img.p_phy_addr[0] = 0;
	R("err-scale-addr", hd_gfx_scale(&s), "");
	R("err-scale-null", hd_gfx_scale(NULL), "");
	memset(&c, 0, sizeof(c));
	img(&c.src_img, &bsrc, FMT_8888, SW, SH);
	img(&c.dst_img, &bdst, FMT_8888, DW, DH);
	c.src_region = (HD_IRECT){ 0, 0, 64, 48 };
	c.dst_pos = (HD_IPOINT){ 40, 30 };
	R("err-copy-outside", hd_gfx_copy(&c), "");
	c.dst_pos = (HD_IPOINT){ 0, 0 };
	c.src_img.format = HD_VIDEO_PXLFMT_YUV420_PLANAR;
	R("err-copy-fmt", hd_gfx_copy(&c), "");
	memset(&o, 0, sizeof(o));
	img(&o.src_img, &bsrc, FMT_8888, SW, SH);
	img(&o.dst_img, &bdst, FMT_8888, DW, DH);
	o.src_region = (HD_IRECT){ 0, 0, 40, 24 };
	o.angle = HD_VIDEO_DIR_ROTATE(45);
	R("err-rot-angle", hd_gfx_rotate(&o), "");
	o.angle = HD_VIDEO_DIR_ROTATE_90;
	o.dst_pos = (HD_IPOINT){ 80, 60 };
	R("err-rot-outside", hd_gfx_rotate(&o), "");
	memset(&d, 0, sizeof(d));
	img(&d.dst_img, &bdst, FMT_420, DW, DH);
	d.rect = (HD_IRECT){ 80, 60, 30, 20 };
	R("err-rect-outside", hd_gfx_draw_rect(&d), "");
	d.rect = (HD_IRECT){ 10, 10, 30, 20 };
	d.type = HD_GFX_RECT_HOLLOW;
	d.thickness = 30;
	R("err-rect-thick", hd_gfx_draw_rect(&d), "");
	d.type = 5;
	R("err-rect-type", hd_gfx_draw_rect(&d), "");
	memset(&l, 0, sizeof(l));
	img(&l.dst_img, &bdst, FMT_UYVY, DW, DH);
	l.start = (HD_UPOINT){ 2, 2 };
	l.end = (HD_UPOINT){ 40, 30 };
	l.thickness = 1;
	R("err-line-slant-uyvy", hd_gfx_draw_line(&l), "");
	memset(&a, 0, sizeof(a));
	a.p_op1 = a.p_op2 = a.p_out = (UINTPTR)&a;
	a.size = 4;
	a.operation = HD_GFX_ARITH_OP_PLUS;
	a.bits = 12;
	R("err-arith-bits", hd_gfx_arithmetic(&a), "");
}

/* crop and memset (the vendor's NA51103 library: HD_OK, nothing done); the rest the open library adds */
static void t_extra(const char *name)
{
	HD_RESULT r;

	if (!strcmp(name, "x-crop")) {
		HD_GFX_IMG_BUF s, d;

		fill(&bsrc, FMT_420, SW, SH, SRC_SEED, 1);
		fill(&bdst, FMT_420, 48, 32, DST_SEED, 1);
		img(&s, &bsrc, FMT_420, SW, SH);
		img(&d, &bdst, FMT_420, 48, 32);
		r = hd_gfx_crop_img(s, (HD_IRECT){ 16, 8, 48, 32 }, d);
		R(name, r, "");
		dump(name, &bdst, FMT_420, 48, 32, 0);
	} else if (!strcmp(name, "x-memset")) {
		HD_GFX_DRAW_RECT p;

		fill(&bdst, FMT_8888, DW, DH, DST_SEED, 1);
		memset(&p, 0, sizeof(p));
		img(&p.dst_img, &bdst, FMT_8888, DW, DH);
		p.color = 0x12345678;
		p.rect = (HD_IRECT){ 6, 6, 50, 40 };
		r = hd_gfx_memset(&p);
		R(name, r, "");
		dump(name, &bdst, FMT_8888, DW, DH, 0);
#ifndef VENDOR_HDAL
	} else if (!strcmp(name, "x-transform")) {
		HD_GFX_COLOR_TRANSFORM t;

		fill(&bsrc, FMT_8888, 64, 48, SRC_SEED, 1);
		fill(&bdst, FMT_420, 64, 48, DST_SEED, 1);
		memset(&t, 0, sizeof(t));
		img(&t.src_img, &bsrc, FMT_8888, 64, 48);
		img(&t.dst_img, &bdst, FMT_420, 64, 48);
		r = hd_gfx_color_transform(&t);
		R(name, r, "");
		dump(name, &bdst, FMT_420, 64, 48, 0);
	} else if (!strcmp(name, "x-memcpy")) {
		void *v;

		fill(&bsrc, FMT_Y8, 1000, 1, SRC_SEED, 1);
		fill(&bdst, FMT_Y8, 1000, 1, DST_SEED, 1);
		v = hd_gfx_memcpy(bdst.pa + 8, bsrc.pa, 900);
		R(name, v ? HD_OK : HD_ERR_NG, "");
		dump(name, &bdst, FMT_Y8, 1000, 1, 0);
	} else if (!strcmp(name, "x-job")) {
		HD_GFX_HANDLE h = 0;
		HD_GFX_DRAW_RECT d[3];
		HD_GFX_DRAW_LINE l;
		HD_GFX_COPY c;
		unsigned int i;

		fill(&bsrc, FMT_420, SW, SH, SRC_SEED, 1);
		fill(&bdst, FMT_420, DW, DH, DST_SEED, 1);
		r = hd_gfx_begin_job(&h);
		R("x-job begin", r, "");
		memset(&c, 0, sizeof(c));
		img(&c.src_img, &bsrc, FMT_420, SW, SH);
		img(&c.dst_img, &bdst, FMT_420, DW, DH);
		c.src_region = (HD_IRECT){ 0, 0, 32, 32 };
		c.dst_pos = (HD_IPOINT){ 60, 36 };
		r = hd_gfx_add_job(h, HD_GFX_OP_COPY, &c);
		R("x-job add copy", r, "");
		memset(d, 0, sizeof(d));
		for (i = 0; i < 3; i++) {
			img(&d[i].dst_img, &bdst, FMT_420, DW, DH);
			d[i].color = 0xff000000 | (0xff0000 >> (8 * i));
			d[i].rect = (HD_IRECT){ 4 + 18 * i, 4, 16, 12 };
			d[i].type = i == 1 ? HD_GFX_RECT_HOLLOW : HD_GFX_RECT_SOLID;
			d[i].thickness = 2;
		}
		r = hd_gfx_add_draw_rect_list(h, d, 3);
		R("x-job add rects", r, "");
		memset(&l, 0, sizeof(l));
		img(&l.dst_img, &bdst, FMT_420, DW, DH);
		l.color = 0xffffffff;
		l.start = (HD_UPOINT){ 4, 30 };
		l.end = (HD_UPOINT){ 50, 30 };
		l.thickness = 2;
		r = hd_gfx_add_draw_line_list(h, &l, 1);
		R("x-job add line", r, "");
		r = hd_gfx_end_job(h);
		R(name, r, "");
		dump(name, &bdst, FMT_420, DW, DH, 0);
		r = hd_gfx_begin_job(&h);
		R("x-job begin2", r, "");
		r = hd_gfx_add_job(h, HD_GFX_OP_DRAW_RECT, &d[0]);
		R("x-job add2", r, "");
		r = hd_gfx_cancel_job(h);
		R("x-job cancel", r, "");
		r = hd_gfx_end_job(h);
		R("x-job end cancelled", r, "");
	} else if (!strcmp(name, "x-affine")) {
		HD_GFX_AFFINE a;

		memset(&a, 0, sizeof(a));
		R(name, hd_gfx_affine(&a), "");
#endif
	}
}

static const char *const extras[] = { "x-crop", "x-memset",
#ifndef VENDOR_HDAL
	"x-transform", "x-memcpy", "x-job", "x-affine"
#endif
};

static int want(char **sel, int n, const char *name)
{
	int i;

	if (!n)
		return 1;
	for (i = 0; i < n; i++)
		if (!strncmp(name, sel[i], strlen(sel[i])))
			return 1;
	return 0;
}

#define N(a)	(sizeof(a) / sizeof((a)[0]))

int main(int argc, char **argv)
{
	int init = 0, list = 0, o, n;
	unsigned int i;
	char **sel;
	HD_RESULT r;

	while ((o = getopt(argc, argv, "il")) != -1) {
		if (o == 'i')
			init = 1;
		else if (o == 'l')
			list = 1;
		else
			return 2;
	}
	sel = argv + optind;
	n = argc - optind;
	if (list) {
		for (i = 0; i < N(scales); i++)
			puts(scales[i].name);
		for (i = 0; i < N(copies); i++)
			puts(copies[i].name);
		for (i = 0; i < N(rots); i++)
			puts(rots[i].name);
		for (i = 0; i < N(rects); i++)
			puts(rects[i].name);
		for (i = 0; i < N(lines); i++)
			puts(lines[i].name);
		puts("arith-*\nerr");
		for (i = 0; i < N(extras); i++)
			puts(extras[i]);
		return 0;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	{
		HD_GFX_SCALE s;

		memset(&s, 0, sizeof(s));
		R("scale before init", hd_gfx_scale(&s), "");
	}
	r = hd_common_init(0);
	R("hd_common_init", r, "");
	if (init && init_pools() < 0)
		return 1;
	r = hd_gfx_init();
	R("hd_gfx_init", r, "");
	R("hd_gfx_init again", hd_gfx_init(), "");
	if (get_buf(&bsrc) < 0 || get_buf(&bsrc2) < 0 || get_buf(&bdst) < 0) {
		printf("hdal-gfx: no blocks\n");
		return 1;
	}
	printf("hdal-gfx: src %#lx src2 %#lx dst %#lx\n", (unsigned long)bsrc.pa, (unsigned long)bsrc2.pa,
	       (unsigned long)bdst.pa);
	for (i = 0; i < N(scales); i++)
		if (want(sel, n, scales[i].name))
			t_scale(&scales[i]);
	for (i = 0; i < N(copies); i++)
		if (want(sel, n, copies[i].name))
			t_copy(&copies[i]);
	for (i = 0; i < N(rots); i++)
		if (want(sel, n, rots[i].name))
			t_rot(&rots[i]);
	for (i = 0; i < N(rects); i++)
		if (want(sel, n, rects[i].name))
			t_rect(&rects[i]);
	for (i = 0; i < N(lines); i++)
		if (want(sel, n, lines[i].name))
			t_line(&lines[i]);
	if (want(sel, n, "arith-plus8"))
		t_arith("arith-plus8", HD_GFX_ARITH_OP_PLUS, 8);
	if (want(sel, n, "arith-minus8"))
		t_arith("arith-minus8", HD_GFX_ARITH_OP_MINUS, 8);
	if (want(sel, n, "arith-mul8"))
		t_arith("arith-mul8", HD_GFX_ARITH_OP_MULTIPLY, 8);
	if (want(sel, n, "arith-plus16"))
		t_arith("arith-plus16", HD_GFX_ARITH_OP_PLUS, 16);
	if (want(sel, n, "arith-mul16"))
		t_arith("arith-mul16", HD_GFX_ARITH_OP_MULTIPLY, 16);
	if (want(sel, n, "err"))
		t_errors();
	for (i = 0; i < N(extras); i++)
		if (want(sel, n, extras[i]))
			t_extra(extras[i]);
	R("hd_gfx_uninit", hd_gfx_uninit(), "");
	R("hd_gfx_uninit again", hd_gfx_uninit(), "");
	hd_common_mem_release_block(bsrc.blk);
	hd_common_mem_release_block(bsrc2.blk);
	hd_common_mem_release_block(bdst.blk);
	/* the pools laid here go too, so that the next program lays its own */
	if (init)
		hd_common_mem_uninit();
	hd_common_uninit();
	return 0;
}
