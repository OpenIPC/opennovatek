// SPDX-License-Identifier: GPL-2.0
/*
 * gfx_test: exercise /dev/kflow_gfx (open_kflow_gfx -> open_kdrv_ssca /
 * open_kdrv_age) the way the HDAL's hd_gfx_* do: scaling, copy, fill,
 * rotate, the capabilities, and requests that must be refused.
 *
 *   gfx_test [-b base] caps|scale|copy|fill|rotate|bad|all|pixels
 *
 * Pictures are laid out from the physical address base (default
 * 0x09600000, memory the HDAL leaves free on AHB80N04R-MH-V3). "all"
 * tests that every job completes, or is refused with the vendor module's
 * return value, without looking at pixels. "pixels" writes SSCA sources
 * through /dev/mem and checks the scaled results (Y8 with two input
 * stripes, Y8 up, NV12, UYVY with four stripes), then AGE copies with
 * format conversion, fills, the eight rotate / flip modes and a
 * src_over blend; it needs a model that does the engines' pixel work
 * (qemu-bench work=ssca / work=age) or the board. Exit status 0 when all did what was expected.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <kdrv_gfx2d/kdrv_ssca.h>
#include <kflow_gfx/gfx_ioctl.h>

static int fd = -1;
static uint32_t base = 0x09600000;
static int fails;

/* ioctl, returning the driver's (negative) value */
static int gfx(unsigned long cmd, void *arg)
{
	return ioctl(fd, cmd, arg) < 0 ? -errno : 0;
}

static void expect(const char *what, int got, int want)
{
	printf("%-44s %4d %s\n", what, got, got == want ? "ok" : "FAILED");
	if (got != want)
		fails++;
}

static struct ssca_img img(uint32_t addr, uint32_t w, uint32_t h, uint32_t fmt)
{
	struct ssca_img m;

	memset(&m, 0, sizeof(m));
	m.addr[0] = addr;
	m.width = w;
	m.height = h;
	m.fmt = fmt;
	switch (fmt) {
	case SSCA_FMT_420SP_UV:
	case SSCA_FMT_420SP_VU:
		m.addr[1] = addr + w * h;
		m.lofs = w;
		break;
	case SSCA_FMT_ARGB8888:
		m.lofs = w * 4;
		break;
	case SSCA_FMT_Y8:
		m.lofs = w;
		break;
	default:
		m.lofs = w * 2;
	}
	return m;
}

static void t_caps(void)
{
	struct gfx_syscaps c;

	memset(&c, 0, sizeof(c));
	expect("IOCTL_GFX_GET_SYSCAPS", gfx(IOCTL_GFX_GET_SYSCAPS, &c), 0);
	printf("  ratio %u min %ux%u max %ux%u align %u/%u\n", c.max_scale_ratio, c.min_width,
	       c.min_height, c.max_width, c.max_height, c.width_align, c.height_align);
	if (c.max_width != 4096 || c.max_scale_ratio != 16)
		fails++;
}

static void t_scale(void)
{
	struct ssca_img in[3], out[3];
	struct gfx_ssca_ioc a = { 1, (uint32_t)(uintptr_t)in, (uint32_t)(uintptr_t)out };

	/* the OSD title's case: a picture down to a small one */
	in[0] = img(base, 704, 576, SSCA_FMT_420SP_UV);
	out[0] = img(base + 0x100000, 352, 288, SSCA_FMT_420SP_UV);
	expect("SCA 704x576 -> 352x288 NV12", gfx(IOCTL_GFX_SCA, &a), 0);
	/* wider than a stripe: 2 and 4 stripes */
	in[0] = img(base, 1920, 1080, SSCA_FMT_420SP_UV);
	out[0] = img(base + 0x400000, 1280, 720, SSCA_FMT_420SP_UV);
	expect("SCA 1920x1080 -> 1280x720 (2 stripes)", gfx(IOCTL_GFX_SCA, &a), 0);
	in[0] = img(base, 3840, 64, SSCA_FMT_422UYVY);
	out[0] = img(base + 0x400000, 3840, 64, SSCA_FMT_422UYVY);
	expect("SCA 3840x64 UYVY (4 stripes)", gfx(IOCTL_GFX_SCA, &a), 0);
	/* three in one ioctl, colour conversions */
	in[0] = img(base, 320, 240, SSCA_FMT_ARGB8888);
	out[0] = img(base + 0x100000, 160, 120, SSCA_FMT_ARGB1555);
	in[1] = img(base, 320, 240, SSCA_FMT_420SP_VU);
	out[1] = img(base + 0x200000, 640, 480, SSCA_FMT_ARGB8888);
	in[2] = img(base, 320, 240, SSCA_FMT_Y8);
	out[2] = img(base + 0x300000, 100, 100, SSCA_FMT_Y8);
	a.job_num = 3;
	expect("SCA 3 jobs", gfx(IOCTL_GFX_SCA, &a), 0);
}

static void t_copy(void)
{
	struct gfx_age_src1 s1;
	struct gfx_age_src2 s2;
	struct gfx_age_blend bl;
	struct gfx_age_dst d;
	struct gfx_age_ioc a = { 1, (uint32_t)(uintptr_t)&s1, (uint32_t)(uintptr_t)&s2,
				 (uint32_t)(uintptr_t)&bl, (uint32_t)(uintptr_t)&d };

	memset(&s1, 0, sizeof(s1));
	memset(&s2, 0, sizeof(s2));
	memset(&bl, 0, sizeof(bl));
	memset(&d, 0, sizeof(d));
	s1.en = 1;
	s1.addr[0] = base;
	s1.width = 320;
	s1.height = 240;
	s1.lofs[0] = 320 * 4;
	s1.fmt = GFX_AGE_UFMT_ARGB8888;
	d.addr[0] = base + 0x200000;
	d.lofs[0] = 640 * 4;
	d.fmt = GFX_AGE_UFMT_ARGB8888;
	expect("AGE_COPY 320x240 ARGB8888", gfx(IOCTL_GFX_AGE_COPY, &a), 0);
}

static void t_fill(void)
{
	struct gfx_age_src2 s2[4];
	struct gfx_age_dst d[4];
	struct gfx_age_ioc a = { 4, 0, (uint32_t)(uintptr_t)s2, 0, (uint32_t)(uintptr_t)d };
	int i;

	memset(s2, 0, sizeof(s2));
	memset(d, 0, sizeof(d));
	/* a hollow rectangle as four solid ones, the way it is drawn */
	for (i = 0; i < 4; i++) {
		s2[i].en = 1;
		s2[i].pat_en = 1;
		s2[i].width = i < 2 ? 200 : 4;
		s2[i].height = i < 2 ? 4 : 100;
		s2[i].fmt = GFX_AGE_UFMT_ARGB1555;
		s2[i].data[0] = 0x1f;
		s2[i].data[1] = 0x80;
		d[i].addr[0] = base + 0x200000 + i * 0x1000;
		d[i].lofs[0] = 1920 * 2;
		d[i].fmt = GFX_AGE_UFMT_ARGB1555;
	}
	expect("AGE_DRAW_RECT 4 fills", gfx(IOCTL_GFX_AGE_DRAW_RECT, &a), 0);
	a.job_num = 1;
	expect("AGE_DRAW_LINE 1 fill", gfx(IOCTL_GFX_AGE_DRAW_LINE, &a), 0);
}

static void t_rotate(void)
{
	struct gfx_age_src1 s1;
	struct gfx_age_dst d;
	struct gfx_age_ioc a = { 1, (uint32_t)(uintptr_t)&s1, 0, 0, (uint32_t)(uintptr_t)&d };

	memset(&s1, 0, sizeof(s1));
	memset(&d, 0, sizeof(d));
	s1.en = 1;
	s1.addr[0] = base;
	s1.addr[1] = base + 640 * 480;
	s1.width = 640;
	s1.height = 480;
	s1.lofs[0] = 640;
	s1.lofs[1] = 640;
	s1.fmt = GFX_AGE_UFMT_Y_UV_420;
	s1.op = 1;
	s1.mode = 1;		/* 90 degrees */
	d.addr[0] = base + 0x200000;
	d.addr[1] = base + 0x200000 + 640 * 480;
	d.lofs[0] = 480;
	d.lofs[1] = 480;
	d.fmt = GFX_AGE_UFMT_Y_UV_420;
	expect("AGE_ROTATE 640x480 NV12 90", gfx(IOCTL_GFX_AGE_ROTATE, &a), 0);
}

static void t_bad(void)
{
	struct ssca_img in = img(base, 704, 576, SSCA_FMT_420SP_UV);
	struct ssca_img out = img(base + 0x100000, 352, 288, SSCA_FMT_420SP_UV);
	struct gfx_ssca_ioc a = { 0, (uint32_t)(uintptr_t)&in, (uint32_t)(uintptr_t)&out };
	struct gfx_age_dst d;
	struct gfx_age_src2 s2;
	struct gfx_age_ioc g = { 1, 0, (uint32_t)(uintptr_t)&s2, 0, (uint32_t)(uintptr_t)&d };

	expect("SCA job_num 0 (-4)", gfx(IOCTL_GFX_SCA, &a), -4);
	a.job_num = 257;
	expect("SCA job_num 257 (-4)", gfx(IOCTL_GFX_SCA, &a), -4);
	a.job_num = 1;
	in.fmt = 9;
	expect("SCA bad format (-2)", gfx(IOCTL_GFX_SCA, &a), -2);
	in.fmt = SSCA_FMT_420SP_UV;
	out.width = 20;		/* 35x: past the 16x the engine does */
	expect("SCA ratio 35 (job fails: -4)", gfx(IOCTL_GFX_SCA, &a), -4);
	memset(&s2, 0, sizeof(s2));
	memset(&d, 0, sizeof(d));
	s2.en = 1;
	s2.pat_en = 1;
	s2.width = 8;
	s2.height = 8;
	d.addr[0] = base;
	d.lofs[0] = 32;
	d.fmt = 0x12345678;
	expect("AGE bad format (-2)", gfx(IOCTL_GFX_AGE_DRAW_RECT, &g), -2);
	expect("unknown ioctl (-14)", gfx(_IOWR('G', 9, int), &g), -14);
	/* still works afterwards */
	out.width = 352;
	expect("SCA after the errors", gfx(IOCTL_GFX_SCA, &a), 0);
}

/*
 * pixels: scale pictures written through /dev/mem and check the result
 * (needs an engine model that does the SSCA's pixel work: qemu-bench's
 * work=ssca, nearest neighbour). Each check allows one source pixel of
 * slack for the sampling position.
 */
static uint8_t *map_phys(int mfd, uint32_t pa, size_t len)
{
	void *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, pa);

	return p == MAP_FAILED ? NULL : p;
}

/* a picture whose value tells the source column: x / div */
static int check_cols(const uint8_t *out, uint32_t ow, uint32_t oh, uint32_t olofs,
		      uint32_t iw, uint32_t div, uint32_t step, const char *what)
{
	uint32_t x, y, bad = 0;

	for (y = 0; y < oh; y++)
		for (x = 0; x < ow; x += step) {
			int want = (int)((uint64_t)x * (iw - 1) / (ow - 1) / div);
			int got = out[y * olofs + x];

			if (got < want - 1 || got > want + 1) {
				if (bad++ < 4)
					printf("  %s (%u,%u) = %d, want %d\n", what, x, y, got, want);
			}
		}
	return bad ? -1 : 0;
}

/*
 * AGE pixels: pictures of 16 x 8 written through /dev/mem, results read
 * back. Expected values: the formats' layouts, BT.601 limited range for
 * type 1, Porter-Duff src_over with source 1 premultiplied (0x104 factor
 * codes, docs/gfx2d.md), the HDAL's rotation modes (gfx_get_age_roate_angle
 * in the stock App: 1 = 90 degrees clockwise, 4 = MIRRORY, 6 = MIRRORX).
 */
#define AW 16
#define AH 8

static int near(int a, int b, int tol)
{
	return a >= b - tol && a <= b + tol;
}

static int age_job(unsigned long cmd, struct gfx_age_src1 *s1, struct gfx_age_src2 *s2,
		   struct gfx_age_blend *bl, struct gfx_age_dst *d)
{
	/* the arrays an ioctl reads must be there; unused ones are zero (disabled) */
	static struct gfx_age_src1 z1;
	static struct gfx_age_src2 z2;
	static struct gfx_age_blend zb;
	struct gfx_age_ioc a = { 1, (uint32_t)(uintptr_t)(s1 ? s1 : &z1),
				 (uint32_t)(uintptr_t)(s2 ? s2 : &z2),
				 (uint32_t)(uintptr_t)(bl ? bl : &zb), (uint32_t)(uintptr_t)d };

	return gfx(cmd, &a);
}

static void a_src1(struct gfx_age_src1 *s, uint32_t addr, uint32_t fmt, int lofs, int w, int h)
{
	memset(s, 0, sizeof(*s));
	s->en = 1;
	s->addr[0] = addr;
	s->addr[1] = addr + 0x10000;
	s->width = w;
	s->height = h;
	s->lofs[0] = lofs;
	s->lofs[1] = lofs;
	s->fmt = fmt;
}

static void a_dst(struct gfx_age_dst *d, uint32_t addr, uint32_t fmt, int lofs, int type)
{
	memset(d, 0, sizeof(*d));
	d->addr[0] = addr;
	d->addr[1] = addr + 0x10000;
	d->lofs[0] = lofs;
	d->lofs[1] = lofs;
	d->fmt = fmt;
	d->type = type;
}

static uint32_t rd32(const uint8_t *p)
{
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr32(uint8_t *p, uint32_t v)
{
	p[0] = v;
	p[1] = v >> 8;
	p[2] = v >> 16;
	p[3] = v >> 24;
}

static void t_age_pixels(int mfd)
{
	const uint32_t sa = base, da = base + 0x100000, ra = base + 0x200000;
	struct gfx_age_src1 s1;
	struct gfx_age_src2 s2;
	struct gfx_age_blend bl;
	struct gfx_age_dst d;
	uint8_t *src = map_phys(mfd, sa, 0x20000), *dst = map_phys(mfd, da, 0x20000);
	uint8_t *rt = map_phys(mfd, ra, 0x20000);
	/* opaque white, black, red, green, blue, grey, then a pattern */
	static const uint32_t cols[] = { 0xffffffff, 0xff000000, 0xffff0000, 0xff00ff00,
					 0xff0000ff, 0xff808080 };
	/* BT.601 limited: Y, U, V of each */
	static const int yuv[][3] = { { 235, 128, 128 }, { 16, 128, 128 }, { 81, 90, 240 },
				      { 145, 54, 34 }, { 41, 240, 110 }, { 126, 128, 128 } };
	uint32_t x, y, bad;
	int k, m;

	if (!src || !dst || !rt) {
		perror("mmap");
		fails++;
		return;
	}
	/* ARGB8888 picture: column x has colour cols[x % 6] in the left half,
	 * a position code (0xff, y, x, 0x5a) in the right half */
	for (y = 0; y < AH; y++)
		for (x = 0; x < AW; x++)
			wr32(src + y * AW * 4 + x * 4, x < 8 ? cols[x % 6] :
			     0xff000000 | (y << 16) | (x << 8) | 0x5a);

	/* copy ARGB8888 -> ARGB8888 */
	memset(dst, 0xee, 0x8000);
	a_src1(&s1, sa, GFX_AGE_UFMT_ARGB8888, AW * 4, AW, AH);
	a_dst(&d, da, GFX_AGE_UFMT_ARGB8888, AW * 4, 0);
	expect("AGE copy ARGB8888 16x8", age_job(IOCTL_GFX_AGE_COPY, &s1, NULL, NULL, &d), 0);
	expect("  pixels", memcmp(dst, src, AW * AH * 4) ? -1 : 0, 0);

	/* ARGB8888 -> NV12, BT.601 limited */
	memset(dst, 0xee, 0x20000);
	a_dst(&d, da, GFX_AGE_UFMT_Y_UV_420, AW, 1);
	expect("AGE copy ARGB8888 -> NV12 (type 1)", age_job(IOCTL_GFX_AGE_COPY, &s1, NULL, NULL, &d), 0);
	for (k = 0, bad = 0; k < 6; k++) {
		int yv = dst[k], u = dst[0x10000 + (k & ~1)], v = dst[0x10000 + (k & ~1) + 1];

		if (!near(yv, yuv[k][0], 3) || (!(k & 1) && (!near(u, yuv[k][1], 4) ||
							   !near(v, yuv[k][2], 4)))) {
			printf("  colour %08x: Y %d U %d V %d, want %d %d %d\n", cols[k], yv, u, v,
			       yuv[k][0], yuv[k][1], yuv[k][2]);
			bad++;
		}
	}
	expect("  Y / UV", bad ? -1 : 0, 0);

	/* and back: NV12 -> ARGB8888 */
	memset(rt, 0xee, 0x8000);
	a_src1(&s1, da, GFX_AGE_UFMT_Y_UV_420, AW, AW, AH);
	a_dst(&d, ra, GFX_AGE_UFMT_ARGB8888, AW * 4, 1);
	expect("AGE copy NV12 -> ARGB8888 (type 1)", age_job(IOCTL_GFX_AGE_COPY, &s1, NULL, NULL, &d), 0);
	for (k = 0, bad = 0; k < 2; k++) {	/* white, black: chroma neutral */
		uint32_t v = rd32(rt + k * 4), w = cols[k];

		for (m = 0; m < 24; m += 8)
			if (!near((v >> m) & 0xff, (w >> m) & 0xff, 4))
				bad++;
		if (bad)
			printf("  pixel %d = %08x, want %08x\n", k, v, w);
	}
	expect("  white / black", bad ? -1 : 0, 0);

	/* ARGB8888 -> ARGB1555 */
	memset(dst, 0xee, 0x8000);
	a_src1(&s1, sa, GFX_AGE_UFMT_ARGB8888, AW * 4, AW, AH);
	a_dst(&d, da, GFX_AGE_UFMT_ARGB1555, AW * 2, 0);
	expect("AGE copy ARGB8888 -> ARGB1555", age_job(IOCTL_GFX_AGE_COPY, &s1, NULL, NULL, &d), 0);
	{
		static const uint16_t want[] = { 0xffff, 0x8000, 0xfc00, 0x83e0, 0x801f, 0xc210 };

		for (k = 0, bad = 0; k < 6; k++) {
			uint16_t v = dst[2 * k] | (dst[2 * k + 1] << 8);

			if (v != want[k]) {
				printf("  colour %08x -> %04x, want %04x\n", cols[k], v, want[k]);
				bad++;
			}
		}
		expect("  pixels", bad ? -1 : 0, 0);
	}

	/* fill ARGB8888 and NV12 */
	memset(&s2, 0, sizeof(s2));
	s2.en = 1;
	s2.pat_en = 1;
	s2.width = AW;
	s2.height = AH;
	s2.fmt = GFX_AGE_UFMT_ARGB8888;
	wr32(s2.data, 0x80123456);
	memset(dst, 0xee, 0x20000);
	a_dst(&d, da, GFX_AGE_UFMT_ARGB8888, AW * 4, 0);
	expect("AGE fill ARGB8888 0x80123456", age_job(IOCTL_GFX_AGE_DRAW_RECT, NULL, &s2, NULL, &d), 0);
	for (k = 0, bad = 0; k < AW * AH; k++)
		bad += rd32(dst + 4 * k) != 0x80123456;
	expect("  pixels", bad ? -1 : 0, 0);
	wr32(s2.data, 0xffff0000);
	memset(dst, 0xee, 0x20000);
	a_dst(&d, da, GFX_AGE_UFMT_Y_UV_420, AW, 1);
	expect("AGE fill NV12 red (type 1)", age_job(IOCTL_GFX_AGE_DRAW_RECT, NULL, &s2, NULL, &d), 0);
	for (k = 0, bad = 0; k < AW * AH; k++)
		bad += !near(dst[k], 81, 3);
	for (k = 0; k < AW * AH / 2; k += 2)
		bad += !near(dst[0x10000 + k], 90, 4) || !near(dst[0x10000 + k + 1], 240, 4);
	if (bad)
		printf("  Y %d U %d V %d, want 81 90 240\n", dst[0], dst[0x10000], dst[0x10001]);
	expect("  pixels", bad ? -1 : 0, 0);

	/* rotations and flips of the position-coded right half (8 x 8) */
	for (m = 0; m < 8; m++) {
		static const char *const name[] = { "0", "90", "180", "270", "MIRRORY (H+0)",
						    "MIRRORY + 90 (H+90)", "MIRRORX (H+180)",
						    "MIRRORY + 270 (H+270)" };
		char what[64];

		a_src1(&s1, sa + 8 * 4, GFX_AGE_UFMT_ARGB8888, AW * 4, 8, AH);
		s1.op = 1;
		s1.mode = m;
		memset(dst, 0xee, 0x8000);
		a_dst(&d, da, GFX_AGE_UFMT_ARGB8888, 8 * 4, 0);
		snprintf(what, sizeof(what), "AGE rotate mode %d (%s)", m, name[m]);
		expect(what, age_job(IOCTL_GFX_AGE_ROTATE, &s1, NULL, NULL, &d), 0);
		for (y = 0, bad = 0; y < 8; y++)
			for (x = 0; x < 8; x++) {
				uint32_t v = rd32(dst + y * 32 + x * 4);
				int sx = (v >> 8 & 0xff) - 8, sy = v >> 16 & 0xff, wx, wy;
				/*
				 * where (sx, sy) goes: rotate clockwise, then for
				 * modes 4..7 mirror top-bottom (the App maps
				 * MIRRORY to 4 and MIRRORX to 6; the order for 5
				 * and 7 is not settled by that)
				 */
				switch (m & 3) {
				case 0: wx = sx; wy = sy; break;
				case 1: wx = 7 - sy; wy = sx; break;
				case 2: wx = 7 - sx; wy = 7 - sy; break;
				default: wx = sy; wy = 7 - sx; break;
				}
				if (m >= 4)
					wy = 7 - wy;
				if ((v & 0xff) != 0x5a || wx != (int)x || wy != (int)y) {
					if (bad++ < 2)
						printf("  (%u,%u) = %08x: source (%d,%d)\n", x, y, v, sx, sy);
				}
			}
		expect("  pixels", bad ? -1 : 0, 0);
	}

	/* blend: src_over, source 1 premultiplied 50% red over opaque blue */
	for (k = 0; k < AW * AH; k++) {
		wr32(src + 4 * k, 0x80800000);
		wr32(rt + 4 * k, 0xff0000ff);
	}
	a_src1(&s1, sa, GFX_AGE_UFMT_ARGB8888, AW * 4, AW, AH);
	memset(&s2, 0, sizeof(s2));
	s2.en = 1;
	s2.addr[0] = ra;
	s2.width = AW;
	s2.height = AH;
	s2.lofs[0] = AW * 4;
	s2.fmt = GFX_AGE_UFMT_ARGB8888;
	memset(&bl, 0, sizeof(bl));
	bl.en = 1;
	bl.type = 3;	/* src_over */
	memset(dst, 0xee, 0x8000);
	a_dst(&d, da, GFX_AGE_UFMT_ARGB8888, AW * 4, 0);
	expect("AGE blend src_over", age_job(IOCTL_GFX_AGE_COPY, &s1, &s2, &bl, &d), 0);
	{
		uint32_t v = rd32(dst);

		bad = !near(v >> 24, 0xff, 2) || !near(v >> 16 & 0xff, 0x80, 2) ||
		      !near(v >> 8 & 0xff, 0, 2) || !near(v & 0xff, 0x7f, 2);
		if (bad)
			printf("  %08x, want ff80007f\n", v);
		expect("  pixel", bad ? -1 : 0, 0);
	}
	munmap(src, 0x20000);
	munmap(dst, 0x20000);
	munmap(rt, 0x20000);
}

static void t_pixels(void)
{
	struct ssca_img in, out;
	struct gfx_ssca_ioc a = { 1, (uint32_t)(uintptr_t)&in, (uint32_t)(uintptr_t)&out };
	const uint32_t dst = base + 0x400000;
	uint8_t *src, *o;
	uint32_t x, y;
	int mfd = open("/dev/mem", O_RDWR | O_SYNC);

	if (mfd < 0) {
		perror("/dev/mem");
		fails++;
		return;
	}
	src = map_phys(mfd, base, 0x400000);
	o = map_phys(mfd, dst, 0x400000);
	if (!src || !o) {
		perror("mmap");
		fails++;
		close(mfd);
		return;
	}
	/* Y8 2048 x 16 -> 1024 x 16: two stripes */
	for (y = 0; y < 16; y++)
		for (x = 0; x < 2048; x++)
			src[y * 2048 + x] = x / 8;
	memset(o, 0xee, 1024 * 16);
	in = img(base, 2048, 16, SSCA_FMT_Y8);
	out = img(dst, 1024, 16, SSCA_FMT_Y8);
	expect("SCA Y8 2048x16 -> 1024x16 (2 stripes)", gfx(IOCTL_GFX_SCA, &a), 0);
	expect("  pixels", check_cols(o, 1024, 16, 1024, 2048, 8, 1, "Y8"), 0);
	/* up: 1400 x 8 -> 3000 x 8, two input stripes */
	for (y = 0; y < 8; y++)
		for (x = 0; x < 1400; x++)
			src[y * 1400 + x] = x / 8;
	memset(o, 0xee, 3000 * 8);
	in = img(base, 1400, 8, SSCA_FMT_Y8);
	out = img(dst, 3000, 8, SSCA_FMT_Y8);
	expect("SCA Y8 1400x8 -> 3000x8 (2 stripes)", gfx(IOCTL_GFX_SCA, &a), 0);
	expect("  pixels", check_cols(o, 3000, 8, 3000, 1400, 8, 1, "Y8 up"), 0);
	/* NV12 704 x 576 -> 352 x 288: Y by column, UV by row */
	for (y = 0; y < 576; y++)
		for (x = 0; x < 704; x++)
			src[y * 704 + x] = x / 4;
	for (y = 0; y < 288; y++)
		for (x = 0; x < 704; x++)
			src[704 * 576 + y * 704 + x] = (x & 1) ? 0x80 + y / 4 : y / 4;
	memset(o, 0xee, 352 * 288 * 3 / 2);
	in = img(base, 704, 576, SSCA_FMT_420SP_UV);
	out = img(dst, 352, 288, SSCA_FMT_420SP_UV);
	expect("SCA NV12 704x576 -> 352x288", gfx(IOCTL_GFX_SCA, &a), 0);
	expect("  Y", check_cols(o, 352, 288, 352, 704, 4, 1, "NV12 Y"), 0);
	{
		uint32_t bad = 0;

		for (y = 0; y < 144; y++) {
			int want = (int)(y * 287 / 143 / 4);
			int u = o[352 * 288 + y * 352], v = o[352 * 288 + y * 352 + 1];

			if (u < want - 1 || u > want + 1 || v < 0x80 + want - 1 || v > 0x80 + want + 1)
				if (bad++ < 4)
					printf("  UV row %u = %d %d, want %d\n", y, u, v, want);
		}
		expect("  UV", bad ? -1 : 0, 0);
	}
	/* UYVY 3840 x 4 -> 1920 x 4: four stripes, luma by column */
	for (y = 0; y < 4; y++)
		for (x = 0; x < 3840; x++) {
			src[y * 7680 + 2 * x] = 0x80;		/* U / V */
			src[y * 7680 + 2 * x + 1] = x / 16;	/* Y */
		}
	memset(o, 0xee, 3840 * 4);
	in = img(base, 3840, 4, SSCA_FMT_422UYVY);
	out = img(dst, 1920, 4, SSCA_FMT_422UYVY);
	expect("SCA UYVY 3840x4 -> 1920x4 (4 stripes)", gfx(IOCTL_GFX_SCA, &a), 0);
	{
		uint32_t bad = 0;

		for (y = 0; y < 4; y++)
			for (x = 0; x < 1920; x++) {
				int want = (int)((uint64_t)x * 3839 / 1919 / 16);
				int yv = o[y * 3840 + 2 * x + 1], c = o[y * 3840 + 2 * x];

				if (yv < want - 1 || yv > want + 1 || c != 0x80)
					if (bad++ < 4)
						printf("  UYVY (%u,%u) = %d/%d, want %d\n", x, y, yv, c, want);
			}
		expect("  pixels", bad ? -1 : 0, 0);
	}
	munmap(src, 0x400000);
	munmap(o, 0x400000);
	t_age_pixels(mfd);
	close(mfd);
}

int main(int argc, char **argv)
{
	const char *what;
	int all;

	if (argc > 2 && !strcmp(argv[1], "-b")) {
		base = strtoul(argv[2], NULL, 0);
		argc -= 2;
		argv += 2;
	}
	if (argc != 2) {
		fprintf(stderr, "usage: gfx_test [-b base] caps|scale|copy|fill|rotate|bad|all|pixels\n");
		return 2;
	}
	what = argv[1];
	fd = open("/dev/" GFX_DEV_NAME, O_RDWR);
	if (fd < 0) {
		perror("/dev/" GFX_DEV_NAME);
		return 1;
	}
	all = !strcmp(what, "all");
	if (all || !strcmp(what, "caps"))
		t_caps();
	if (all || !strcmp(what, "scale"))
		t_scale();
	if (all || !strcmp(what, "copy"))
		t_copy();
	if (all || !strcmp(what, "fill"))
		t_fill();
	if (all || !strcmp(what, "rotate"))
		t_rotate();
	if (!strcmp(what, "pixels"))
		t_pixels();
	if (all || !strcmp(what, "bad"))
		t_bad();
	close(fd);
	printf("gfx_test: %d failed\n", fails);
	return fails ? 1 : 0;
}
