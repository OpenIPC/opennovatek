// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Host test: hd_gfx against the fake kernel. The arrays each call sends to
 * /dev/kflow_gfx are the ones Novatek's NA51103 library sent for the same
 * calls of tools/hdal-gfx.c (its ioctl trace, same picture addresses: a
 * 96x64 source at 0x118e0000, a 96x72 destination at 0x118a0000); the CPU
 * jobs (slanted lines, memset, arithmetic) are checked in the fake HDAL
 * memory.
 */
#include <string.h>

#include "fake_sys.h"
#include "hdal.h"
#include "kapi.h"

#define SRC	0x118e0000u
#define DST	0x118a0000u
#define F420	HD_VIDEO_PXLFMT_YUV420
#define F8888	HD_VIDEO_PXLFMT_ARGB8888
#define F1555	HD_VIDEO_PXLFMT_ARGB1555

static void img(HD_GFX_IMG_BUF *i, UINT32 pa, HD_VIDEO_PXLFMT f, UINT32 w, UINT32 h)
{
	memset(i, 0, sizeof(*i));
	i->dim.w = w;
	i->dim.h = h;
	i->format = f;
	i->p_phy_addr[0] = pa;
}

static unsigned char *mem(UINT32 pa)
{
	return fake_mem + (pa - FAKE_MEM_BASE);
}

static void scale(void)
{
	HD_GFX_SCALE s;

	memset(&s, 0, sizeof(s));
	img(&s.src_img, SRC, F420, 96, 64);
	img(&s.dst_img, DST, F420, 96, 72);
	s.src_region = (HD_IRECT){ 8, 8, 48, 32 };
	s.dst_region = (HD_IRECT){ 8, 8, 80, 56 };
	fk.nr_gfx = 0;
	CHECK_EQ(hd_gfx_scale(&s), HD_OK);
	CHECK_EQ(fk.nr_gfx, 1);
	CHECK_EQ(fk.gfx_cmds[0], 0xc00c4701 + (KAPI_LP64 ? 0xc0000 : 0));
	CHECK_EQ(fk.gfx_jobs, 1);
	CHECK_EQ(fk.gfx_in[0].addr[0], 0x118e0308);
	CHECK_EQ(fk.gfx_in[0].addr[1], 0x118e1988);
	CHECK_EQ(fk.gfx_in[0].width, 48);
	CHECK_EQ(fk.gfx_in[0].height, 32);
	CHECK_EQ(fk.gfx_in[0].lofs, 96);
	CHECK_EQ(fk.gfx_in[0].fmt, 6);
	CHECK_EQ(fk.gfx_in[0].alpha, 0xff);
	CHECK_EQ(fk.gfx_out[0].addr[0], 0x118a0308);
	CHECK_EQ(fk.gfx_out[0].addr[1], 0x118a1c88);
	CHECK_EQ(fk.gfx_out[0].width, 80);
	CHECK_EQ(fk.gfx_out[0].height, 56);
	CHECK_EQ(fk.gfx_out[0].alpha, 0x80);
	/* a line offset of its own, and a UV plane elsewhere */
	s.src_img.lineoffset[0] = s.src_img.lineoffset[1] = 128;
	s.src_img.p_phy_addr[1] = 0x11900000;
	CHECK_EQ(hd_gfx_scale(&s), HD_OK);
	CHECK_EQ(fk.gfx_in[0].addr[0], SRC + 8 * 128 + 8);
	CHECK_EQ(fk.gfx_in[0].addr[1], 0x11900000 + 4 * 128 + 8);
	CHECK_EQ(fk.gfx_in[0].lofs, 128);
	/* the vendor's answers */
	s.dst_region = (HD_IRECT){ 0, 0, 2, 2 };
	CHECK_EQ(hd_gfx_scale(&s), HD_ERR_NG);		/* more than 16 times */
	s.dst_region = (HD_IRECT){ 60, 0, 48, 32 };
	CHECK_EQ(hd_gfx_scale(&s), HD_ERR_NG);		/* outside */
	s.dst_region = (HD_IRECT){ 0, 0, 48, 32 };
	s.dst_img.format = HD_VIDEO_PXLFMT_RGB565;
	CHECK_EQ(hd_gfx_scale(&s), HD_ERR_NG);
	s.dst_img.format = F420;
	s.dst_img.p_phy_addr[0] = 0;
	CHECK_EQ(hd_gfx_scale(&s), HD_ERR_PARAM);
	s.dst_img.p_phy_addr[0] = 0x1000;		/* not HDAL memory */
	CHECK_EQ(hd_gfx_scale(&s), HD_ERR_PARAM);
	CHECK_EQ(hd_gfx_scale(NULL), HD_ERR_ABORT);
}

static void copy(void)
{
	HD_GFX_COPY c;

	memset(&c, 0, sizeof(c));
	img(&c.src_img, SRC, F1555, 96, 64);
	img(&c.dst_img, DST, F1555, 96, 72);
	c.src_region = (HD_IRECT){ 6, 2, 50, 40 };
	c.dst_pos = (HD_IPOINT){ 30, 20 };
	fk.nr_gfx = 0;
	CHECK_EQ(hd_gfx_copy(&c), HD_OK);
	CHECK_EQ(fk.gfx_cmds[0], 0xc0144702 + (KAPI_LP64 ? 0x140000 : 0));
	CHECK_EQ(fk.gfx_s1[0].en, 1);
	CHECK_EQ(fk.gfx_s1[0].addr[0], 0x118e018c);
	CHECK_EQ(fk.gfx_s1[0].width, 50);
	CHECK_EQ(fk.gfx_s1[0].height, 40);
	CHECK_EQ(fk.gfx_s1[0].lofs[0], 192);
	CHECK_EQ(fk.gfx_s1[0].fmt, 0x05040005);
	CHECK_EQ(fk.gfx_s1[0].op, 0);
	CHECK_EQ(fk.gfx_s1[0].alpha[0], 0);
	CHECK_EQ(fk.gfx_s1[0].alpha[1], 0xff);
	CHECK_EQ(fk.gfx_s2[0].en, 0);
	CHECK_EQ(fk.gfx_bl[0].en, 0);
	CHECK_EQ(fk.gfx_d[0].addr[0], 0x118a0f3c);
	CHECK_EQ(fk.gfx_d[0].fmt, 0x05040005);
	CHECK_EQ(fk.gfx_d[0].lofs[0], 192);
	/* alpha 1: over the destination (the vendor's copy-1555-blend) */
	img(&c.dst_img, DST, F420, 96, 72);
	c.src_region = (HD_IRECT){ 0, 0, 64, 48 };
	c.dst_pos = (HD_IPOINT){ 16, 16 };
	c.alpha = 1;
	CHECK_EQ(hd_gfx_copy(&c), HD_OK);
	CHECK_EQ(fk.gfx_s2[0].en, 1);
	CHECK_EQ(fk.gfx_s2[0].pat_en, 0);
	CHECK_EQ(fk.gfx_s2[0].addr[0], 0x118a0610);
	CHECK_EQ(fk.gfx_s2[0].addr[1], 0x118a1e10);
	CHECK_EQ(fk.gfx_s2[0].width, 64);
	CHECK_EQ(fk.gfx_s2[0].height, 48);
	CHECK_EQ(fk.gfx_s2[0].lofs[0], 96);
	CHECK_EQ(fk.gfx_s2[0].lofs[1], 96);
	CHECK_EQ(fk.gfx_s2[0].fmt, 0x19100011);
	CHECK_EQ(fk.gfx_bl[0].en, 1);
	CHECK_EQ(fk.gfx_bl[0].mode, 2);
	CHECK_EQ(fk.gfx_bl[0].type, 0);
	CHECK_EQ(fk.gfx_d[0].addr[1], 0x118a1e10);
	c.dst_pos = (HD_IPOINT){ 40, 30 };
	CHECK_EQ(hd_gfx_copy(&c), HD_ERR_NG);
	/* crop: a copy to the corner */
	img(&c.src_img, SRC, F420, 96, 64);
	img(&c.dst_img, DST, F420, 48, 32);
	CHECK_EQ(hd_gfx_crop_img(c.src_img, (HD_IRECT){ 16, 8, 48, 32 }, c.dst_img), HD_OK);
	CHECK_EQ(fk.gfx_s1[0].addr[0], SRC + 8 * 96 + 16);
	CHECK_EQ(fk.gfx_s1[0].addr[1], SRC + 96 * 64 + 4 * 96 + 16);
	CHECK_EQ(fk.gfx_d[0].addr[0], DST);
	CHECK_EQ(fk.gfx_d[0].addr[1], DST + 48 * 32);
	CHECK_EQ(fk.gfx_d[0].lofs[0], 48);
}

static void rotate(void)
{
	static const struct { UINT32 dir; unsigned int mode; } m[] = {
		{ HD_VIDEO_DIR_ROTATE_90, 1 }, { HD_VIDEO_DIR_ROTATE_180, 2 }, { HD_VIDEO_DIR_ROTATE_270, 3 },
		{ HD_VIDEO_DIR_MIRRORY, 4 }, { HD_VIDEO_DIR_MIRRORY | HD_VIDEO_DIR_ROTATE_90, 5 },
		{ HD_VIDEO_DIR_MIRRORX, 6 }, { HD_VIDEO_DIR_MIRRORY | HD_VIDEO_DIR_ROTATE_270, 7 },
	};
	HD_GFX_ROTATE r;
	unsigned int i;

	memset(&r, 0, sizeof(r));
	img(&r.src_img, SRC, F8888, 96, 64);
	img(&r.dst_img, DST, F8888, 96, 72);
	r.src_region = (HD_IRECT){ 4, 2, 40, 24 };
	r.dst_pos = (HD_IPOINT){ 8, 8 };
	for (i = 0; i < sizeof(m) / sizeof(m[0]); i++) {
		r.angle = m[i].dir;
		fk.nr_gfx = 0;
		CHECK_EQ(hd_gfx_rotate(&r), HD_OK);
		CHECK_EQ(fk.gfx_cmds[0], 0xc0144705 + (KAPI_LP64 ? 0x140000 : 0));
		CHECK_EQ(fk.gfx_s1[0].addr[0], 0x118e0310);
		CHECK_EQ(fk.gfx_s1[0].op, 1);
		CHECK_EQ(fk.gfx_s1[0].mode, m[i].mode);
		CHECK_EQ(fk.gfx_d[0].addr[0], 0x118a0c20);
		CHECK_EQ(fk.gfx_d[0].lofs[0], 384);
	}
	r.angle = HD_VIDEO_DIR_NONE;
	CHECK_EQ(hd_gfx_rotate(&r), HD_ERR_NG);
	r.angle = HD_VIDEO_DIR_ROTATE_90;
	r.dst_pos = (HD_IPOINT){ 80, 60 };		/* the vendor's: HD_OK, drawn outside */
	CHECK_EQ(hd_gfx_rotate(&r), HD_ERR_NG);
}

static void rects(void)
{
	static const UINT32 bars[4][3] = {	/* the vendor's: dst address, width, height */
		{ 0x118a030c, 60, 4 }, { 0x118a0348, 4, 40 }, { 0x118a120c, 64, 4 }, { 0x118a030c, 4, 40 },
	};
	HD_GFX_DRAW_RECT d;
	unsigned int i;

	memset(&d, 0, sizeof(d));
	img(&d.dst_img, DST, F420, 96, 72);
	d.color = 0xffff0000;
	d.rect = (HD_IRECT){ 10, 10, 30, 20 };
	fk.nr_gfx = 0;
	CHECK_EQ(hd_gfx_draw_rect(&d), HD_OK);
	CHECK_EQ(fk.gfx_cmds[0], 0xc0144703 + (KAPI_LP64 ? 0x140000 : 0));
	CHECK_EQ(fk.gfx_s1[0].en, 0);
	CHECK_EQ(fk.gfx_s2[0].en, 1);
	CHECK_EQ(fk.gfx_s2[0].pat_en, 1);
	CHECK_EQ(fk.gfx_s2[0].addr[0], 0);
	CHECK_EQ(fk.gfx_s2[0].width, 30);
	CHECK_EQ(fk.gfx_s2[0].height, 20);
	CHECK_EQ(fk.gfx_s2[0].lofs[0], 96);
	CHECK_EQ(fk.gfx_s2[0].lofs[1], 96);
	CHECK_EQ(fk.gfx_s2[0].fmt, 0x19100011);
	CHECK(!memcmp(fk.gfx_s2[0].data, "\x00\x00\xff\xff", 4));
	CHECK_EQ(fk.gfx_s2[0].ext[0], 0);
	CHECK_EQ(fk.gfx_s2[0].ext[1], 0xff);
	CHECK_EQ(fk.gfx_d[0].addr[0], 0x118a03ca);
	CHECK_EQ(fk.gfx_d[0].addr[1], 0x118a1cea);
	d.type = HD_GFX_RECT_HOLLOW;
	d.thickness = 4;
	d.color = 0xff00ff00;
	d.rect = (HD_IRECT){ 12, 8, 60, 40 };
	fk.nr_gfx = 0;
	CHECK_EQ(hd_gfx_draw_rect(&d), HD_OK);
	CHECK_EQ(fk.nr_gfx, 1);
	CHECK_EQ(fk.gfx_jobs, 4);
	for (i = 0; i < 4; i++) {
		CHECK_EQ(fk.gfx_d[i].addr[0], bars[i][0]);
		CHECK_EQ(fk.gfx_s2[i].width, bars[i][1]);
		CHECK_EQ(fk.gfx_s2[i].height, bars[i][2]);
	}
	/* ARGB1555 colours: the vendor's bytes */
	img(&d.dst_img, DST, F1555, 96, 72);
	d.type = HD_GFX_RECT_SOLID;
	d.color = 0x011f1f00;
	d.rect = (HD_IRECT){ 9, 1, 33, 17 };
	CHECK_EQ(hd_gfx_draw_rect(&d), HD_OK);
	CHECK(!memcmp(fk.gfx_s2[0].data, "\x00\xf8\xf8\x08", 4));
	CHECK_EQ(fk.gfx_s2[0].lofs[0], 192);
	CHECK_EQ(fk.gfx_d[0].addr[0], 0x118a00d2);
	d.type = 5;
	CHECK_EQ(hd_gfx_draw_rect(&d), HD_ERR_NG);
	d.type = HD_GFX_RECT_HOLLOW;
	d.thickness = 17;
	CHECK_EQ(hd_gfx_draw_rect(&d), HD_ERR_NG);
	d.rect = (HD_IRECT){ 80, 60, 30, 20 };
	CHECK_EQ(hd_gfx_draw_rect(&d), HD_ERR_NG);
	/* memset: raw values, by the CPU */
	img(&d.dst_img, DST, F8888, 96, 72);
	memset(mem(DST), 0xee, 96 * 72 * 4);
	d.color = 0x12345678;
	d.rect = (HD_IRECT){ 6, 6, 50, 40 };
	CHECK_EQ(hd_gfx_memset(&d), HD_OK);
	CHECK(!memcmp(mem(DST + 6 * 384 + 24), "\x78\x56\x34\x12", 4));
	CHECK(!memcmp(mem(DST + 45 * 384 + 55 * 4), "\x78\x56\x34\x12", 4));
	CHECK_EQ(mem(DST + 45 * 384 + 56 * 4)[0], 0xee);
	CHECK_EQ(mem(DST + 46 * 384 + 55 * 4)[0], 0xee);
}

static void lines(void)
{
	HD_GFX_DRAW_LINE l;
	unsigned char *y, *uv;

	memset(&l, 0, sizeof(l));
	img(&l.dst_img, DST, F420, 96, 72);
	l.color = 0xffff0000;
	l.start = (HD_UPOINT){ 10, 20 };
	l.end = (HD_UPOINT){ 80, 20 };
	l.thickness = 2;
	fk.nr_gfx = 0;
	CHECK_EQ(hd_gfx_draw_line(&l), HD_OK);
	CHECK_EQ(fk.gfx_cmds[0], 0xc0144704 + (KAPI_LP64 ? 0x140000 : 0));
	CHECK_EQ(fk.gfx_s2[0].width, 70);
	CHECK_EQ(fk.gfx_s2[0].height, 2);
	CHECK_EQ(fk.gfx_d[0].addr[0], 0x118a078a);
	CHECK_EQ(fk.gfx_d[0].addr[1], 0x118a1eca);
	l.start = (HD_UPOINT){ 80, 30 };	/* right to left */
	l.end = (HD_UPOINT){ 10, 30 };
	CHECK_EQ(hd_gfx_draw_line(&l), HD_OK);
	CHECK_EQ(fk.gfx_d[0].addr[0], 0x118a0b4a);
	img(&l.dst_img, DST, F8888, 96, 72);
	l.start = (HD_UPOINT){ 30, 4 };
	l.end = (HD_UPOINT){ 30, 60 };
	l.thickness = 3;
	CHECK_EQ(hd_gfx_draw_line(&l), HD_OK);
	CHECK_EQ(fk.gfx_s2[0].width, 3);
	CHECK_EQ(fk.gfx_s2[0].height, 56);
	CHECK_EQ(fk.gfx_d[0].addr[0], 0x118a0678);
	/* slanted: the CPU, not the engine; 4:2:0 and ARGB1555 only */
	l.end = (HD_UPOINT){ 60, 40 };
	CHECK_EQ(hd_gfx_draw_line(&l), HD_ERR_NG);
	img(&l.dst_img, DST, F420, 96, 72);
	memset(mem(DST), 0x80, 96 * 72 * 3 / 2);
	l.color = 0xff0000ff;	/* bytes 1..3: R G B = 0, 0, 0xff */
	l.start = (HD_UPOINT){ 6, 4 };
	l.end = (HD_UPOINT){ 70, 50 };
	l.thickness = 2;
	fk.nr_gfx = 0;
	CHECK_EQ(hd_gfx_draw_line(&l), HD_OK);
	CHECK_EQ(fk.nr_gfx, 0);
	y = mem(DST);
	uv = mem(DST + 96 * 72);
	/* rows of the vendor's picture (u6 g-v1, line-420-slant): y 2 x 6, y 6 x 6..11 */
	CHECK_EQ(y[2 * 96 + 6], 29);
	CHECK_EQ(y[2 * 96 + 7], 0x80);
	CHECK_EQ(y[6 * 96 + 6], 29);
	CHECK_EQ(y[6 * 96 + 11], 29);
	CHECK_EQ(y[6 * 96 + 12], 0x80);
	CHECK_EQ(uv[1 * 96 + 6], 107);	/* Cr */
	CHECK_EQ(uv[1 * 96 + 7], 255);	/* Cb */
	img(&l.dst_img, DST, F1555, 96, 72);
	memset(mem(DST), 0, 96 * 72 * 2);
	l.color = 0x01001f1f;
	l.start = (HD_UPOINT){ 80, 6 };
	l.end = (HD_UPOINT){ 10, 60 };
	l.thickness = 1;
	CHECK_EQ(hd_gfx_draw_line(&l), HD_OK);
	CHECK_EQ(mem(DST + 5 * 192 + 80 * 2)[0], 0x01);
	CHECK_EQ(mem(DST + 5 * 192 + 80 * 2)[1], 0xfc);
	CHECK_EQ(mem(DST + 5 * 192 + 79 * 2)[1], 0);
}

static void arith(void)
{
	unsigned char a[8] = { 1, 2, 3, 250, 5, 6, 7, 8 }, b[8] = { 10, 20, 30, 10, 1, 1, 1, 1 }, o[8];
	HD_GFX_ARITHMETIC p;

	memset(&p, 0, sizeof(p));
	p.p_op1 = (UINTPTR)a;
	p.p_op2 = (UINTPTR)b;
	p.p_out = (UINTPTR)o;
	p.size = 4;
	p.bits = 8;
	p.operation = HD_GFX_ARITH_OP_PLUS;
	CHECK_EQ(hd_gfx_arithmetic(&p), HD_OK);
	CHECK(!memcmp(o, "\x0b\x16\x21\x04", 4));
	p.operation = HD_GFX_ARITH_OP_MINUS;
	CHECK_EQ(hd_gfx_arithmetic(&p), HD_OK);
	CHECK(!memcmp(o, "\xf7\xee\xe5\xf0", 4));
	p.operation = HD_GFX_ARITH_OP_MULTIPLY;
	p.bits = 16;
	p.size = 2;
	CHECK_EQ(hd_gfx_arithmetic(&p), HD_OK);	/* 0x0201 * 0x140a, 0xfa03 * 0x0a1e */
	CHECK_EQ(o[0] | o[1] << 8, (0x0201 * 0x140a) & 0xffff);
	CHECK_EQ(o[2] | o[3] << 8, (0xfa03 * 0x0a1e) & 0xffff);
	p.bits = 12;
	CHECK_EQ(hd_gfx_arithmetic(&p), HD_ERR_PARAM);
	p.bits = 8;
	p.p_out = 0;
	CHECK_EQ(hd_gfx_arithmetic(&p), HD_ERR_PARAM);
}

static void job_list(void)
{
	HD_GFX_HANDLE h = 0, h2 = 0;
	HD_GFX_DRAW_RECT d[3];
	HD_GFX_DRAW_LINE l;
	HD_GFX_COPY c;
	unsigned int i;

	CHECK_EQ(hd_gfx_begin_job(&h), HD_OK);
	CHECK(h != 0);
	memset(&c, 0, sizeof(c));
	img(&c.src_img, SRC, F420, 96, 64);
	img(&c.dst_img, DST, F420, 96, 72);
	c.src_region = (HD_IRECT){ 0, 0, 32, 32 };
	c.dst_pos = (HD_IPOINT){ 60, 36 };
	CHECK_EQ(hd_gfx_add_job(h, HD_GFX_OP_COPY, &c), HD_OK);
	memset(d, 0, sizeof(d));
	for (i = 0; i < 3; i++) {
		img(&d[i].dst_img, DST, F420, 96, 72);
		d[i].color = 0xff000000 | (0xff0000 >> (8 * i));
		d[i].rect = (HD_IRECT){ 4 + 18 * i, 4, 16, 12 };
		d[i].type = i == 1 ? HD_GFX_RECT_HOLLOW : HD_GFX_RECT_SOLID;
		d[i].thickness = 2;
	}
	CHECK_EQ(hd_gfx_add_draw_rect_list(h, d, 3), HD_OK);
	memset(&l, 0, sizeof(l));
	img(&l.dst_img, DST, F420, 96, 72);
	l.start = (HD_UPOINT){ 4, 30 };
	l.end = (HD_UPOINT){ 50, 30 };
	l.thickness = 2;
	CHECK_EQ(hd_gfx_add_draw_line_list(h, &l, 1), HD_OK);
	CHECK_EQ(hd_gfx_add_job(h, HD_GFX_OP_AFFINE, &l), HD_ERR_NOT_SUPPORT);
	fk.nr_gfx = 0;
	CHECK_EQ(hd_gfx_end_job(h), HD_OK);
	CHECK_EQ(fk.nr_gfx, 3);		/* copy; six rectangles in one request; the line */
	CHECK_EQ(fk.gfx_cmds[1], 0xc0144703 + (KAPI_LP64 ? 0x140000 : 0));
	CHECK_EQ(fk.gfx_cmds[2], 0xc0144704 + (KAPI_LP64 ? 0x140000 : 0));
	CHECK_EQ(hd_gfx_end_job(h), HD_ERR_PARAM);	/* gone */
	CHECK_EQ(hd_gfx_begin_job(&h2), HD_OK);
	CHECK_EQ(hd_gfx_add_job(h2, HD_GFX_OP_DRAW_RECT, &d[0]), HD_OK);
	fk.nr_gfx = 0;
	CHECK_EQ(hd_gfx_cancel_job(h2), HD_OK);
	CHECK_EQ(hd_gfx_end_job(h2), HD_ERR_PARAM);
	CHECK_EQ(fk.nr_gfx, 0);
}

int main(void)
{
	HD_GFX_SCALE s;

	memset(&s, 0, sizeof(s));
	CHECK_EQ(hd_gfx_scale(&s), HD_ERR_INIT);	/* before hd_gfx_init: the vendor's -20 */
	CHECK_EQ(hd_common_init(1), HD_OK);
	fk.mem_state = 1;
	CHECK_EQ(hd_gfx_init(), HD_OK);
	CHECK_EQ(fk.gfx_cmds[0], 0xc01c4706);
	CHECK_EQ(hd_gfx_init(), HD_OK);
	scale();
	copy();
	rotate();
	rects();
	lines();
	arith();
	job_list();
	CHECK(hd_gfx_memcpy(DST + 8, SRC, 900) != NULL);
	CHECK_EQ(hd_gfx_uninit(), HD_OK);
	CHECK_EQ(hd_gfx_uninit(), HD_OK);
	CHECK_EQ(hd_gfx_draw_rect(NULL), HD_ERR_ABORT);
	hd_common_uninit();
	printf("gfx_test: %s\n", test_failures ? "FAILED" : "ok");
	return test_failures != 0;
}
