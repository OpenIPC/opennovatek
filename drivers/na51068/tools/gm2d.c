// SPDX-License-Identifier: GPL-2.0
/*
 * gm2d: exercise /dev/gm2d (open_gm2d, or the vendor's gm2d.ko) the way
 * libgm2d does: map the command buffer and the registers, take the
 * library locks, write command lists, run them with GM2D_START_BLOCK.
 *
 *   gm2d [-b base] abi|pixels|all
 *
 * "abi" checks the mapping rules, the hardware information, the locks,
 * the clock ioctls and the refusals. "pixels" draws through command lists
 * of its own (the encoding libgm2d uses, docs/gm2d.md) into pictures at
 * physical address base (default 0x08000000, in the boards' media area),
 * written and read through /dev/mem: fills, a line, a pixel in ARGB1555,
 * ARGB8888 and UYVY, copies with format conversion, the five rotations
 * and mirrors, a 2x scale, and SSCA jobs (Y8 2:1 down, NV12 2:1 down,
 * UYVY to NV12). It needs a model that does the engines' work
 * (qemu-bench nt98321 / nt98323) or the board. Last, without
 * CAP_SYS_RAWIO, the mapping and START_BLOCK are refused (open module;
 * the vendor's allowed both). Exit status 0 when every check passed.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <linux/capability.h>
#include <kdrv_gfx2d/gm2d68.h>

static int fd = -1, fails;
static uint32_t base = 0x08000000;
static struct gm2d_shared *sh;
static volatile uint32_t *io;
static uint8_t *mem;		/* base.. through /dev/mem */
#define MEM_SIZE 0x400000

static int xioctl(unsigned long cmd, unsigned long arg)
{
	int r = ioctl(fd, cmd, arg);

	return r < 0 ? -errno : r;
}

static void expect(const char *what, long got, long want)
{
	printf("%-48s %8ld %s\n", what, got, got == want ? "ok" : "FAILED");
	if (got != want)
		fails++;
}

/* ---- command lists ---- */

static uint32_t *cl;
static unsigned int cn;

static void cl_begin(void)
{
	cl = sh->cbuffer[sh->sw_buffer & 1];
	cn = 0;
}

static void cmd(uint32_t reg, uint32_t val)
{
	cl[cn++] = reg;
	cl[cn++] = val;
}

static int cl_run(void)
{
	int r;

	sh->sw_ready = cn;
	r = xioctl(GM2D_START_BLOCK, 0);
	return r;
}

static uint32_t pa(uint32_t off)
{
	return base + off;
}

/* the target: libgm2d's preamble */
static void target(uint32_t off, uint32_t w, uint32_t h, uint32_t fmt, uint32_t bpp)
{
	cmd(GM2D_LL_WAIT_GM2D | GM2D_LL_NOP, 0);
	cmd(GM2D_TARGET_BAR, pa(off));
	cmd(GM2D_TARGET_STRIDE, w * bpp);
	cmd(GM2D_TARGET_RESOLXY, h << 16 | w);
	cmd(GM2D_TARGET_MODE, 0x80000000u | fmt);
	cmd(GM2D_CLIPMIN, 0);
	cmd(GM2D_CLIPMAX, h << 16 | w);
}

/* color: ARGB; the engine's draw colour register takes it as RGBA (the SDK's libgm2d rotates it so) */
static int draw(uint32_t op, uint32_t color, int x0, int y0, int x1, int y1)
{
	cmd(GM2D_DRAW_COLOR, color << 8 | color >> 24);
	cmd(GM2D_TARGET_BLEND, GM2D_BLEND_SRCCOPY);
	cmd(GM2D_DRAW_STARTXY, (uint32_t)y0 << 16 | (uint32_t)x0);
	if (op != GM2D_DRAW_PIXEL)
		cmd(GM2D_DRAW_ENDXY, (uint32_t)y1 << 16 | (uint32_t)x1);
	cmd(GM2D_LL_WAIT_GM2D | GM2D_DRAW_CMD, op);
	cmd(GM2D_LL_WAIT_GM2D | GM2D_LL_WAIT_SSCA | GM2D_LL_NOP, 0);
	return cl_run();
}

/* blit the source (soff, sw x sh, sstride) with (0,0) at (dx,dy) */
static int blit(uint32_t soff, uint32_t sw, uint32_t shh, uint32_t sstride, uint32_t sfmt,
		uint32_t rot, int dx, int dy, uint32_t dw, uint32_t dh)
{
	uint32_t c = sfmt | rot << GM2D_BLIT_ROT_SHIFT;

	cmd(GM2D_BLIT_SRCSTRIDE, sstride);
	cmd(GM2D_SWAP_YUV, 0);
	cmd(GM2D_TARGET_BLEND, GM2D_BLEND_SRCCOPY);
	cmd(GM2D_BLIT_SRCADDR, pa(soff));
	cmd(GM2D_BLIT_SRCRESOL, shh << 16 | sw);
	cmd(GM2D_BLIT_DSTADDR, (uint32_t)dy << 16 | (uint32_t)dx);
	if (dw) {
		cmd(GM2D_BLIT_DSTYXSIZE, dh << 16 | dw);
		cmd(GM2D_BLIT_SCALE_XFN, (sw << GM2D_SCALE_SHIFT) / dw);
		cmd(GM2D_BLIT_SCALE_YFN, (shh << GM2D_SCALE_SHIFT) / dh);
		c |= (dw > sw ? GM2D_SCALE_UP : GM2D_SCALE_DOWN) << GM2D_BLIT_XSCALE_SHIFT;
		c |= (dh > shh ? GM2D_SCALE_UP : GM2D_SCALE_DOWN) << GM2D_BLIT_YSCALE_SHIFT;
	}
	cmd(GM2D_LL_WAIT_GM2D | GM2D_BLIT_CMD, c);
	cmd(GM2D_LL_WAIT_GM2D | GM2D_LL_WAIT_SSCA | GM2D_LL_NOP, 0);
	return cl_run();
}

/* ---- pictures ---- */

static uint16_t rd16(uint32_t off) { uint16_t v; memcpy(&v, mem + off, 2); return v; }
static uint32_t rd32(uint32_t off) { uint32_t v; memcpy(&v, mem + off, 4); return v; }
static void wr16(uint32_t off, uint16_t v) { memcpy(mem + off, &v, 2); }
static void wr32(uint32_t off, uint32_t v) { memcpy(mem + off, &v, 4); }

#define T0	0x000000	/* targets */
#define S0	0x100000	/* sources */
#define S1	0x200000

static void test_draw(void)
{
	int x, y, bad = 0;

	/* ARGB1555 64 x 32: fill (4,2)-(19,9) with 0xff345678 -> 0x994F */
	memset(mem + T0, 0, 64 * 32 * 2);
	cl_begin();
	target(T0, 64, 32, GM2D_FMT_ARGB1555, 2);
	expect("fill ARGB1555 runs", draw(GM2D_DRAW_FILL, 0xff345678, 4, 2, 19, 9), 0);
	for (y = 0; y < 32; y++)
		for (x = 0; x < 64; x++) {
			int in = x >= 4 && x <= 19 && y >= 2 && y <= 9;

			bad += rd16(T0 + (y * 64 + x) * 2) != (in ? 0x994F : 0);
		}
	expect("fill ARGB1555 pixels wrong", bad, 0);

	/* a line (1,2)-(30,20) in ARGB8888 and a pixel */
	memset(mem + T0, 0, 64 * 32 * 4);
	cl_begin();
	target(T0, 64, 32, GM2D_FMT_ARGB8888, 4);
	expect("line ARGB8888 runs", draw(GM2D_DRAW_LINE, 0xff00ff00, 1, 2, 30, 20), 0);
	expect("line start", rd32(T0 + (2 * 64 + 1) * 4), 0xff00ff00);
	expect("line end", rd32(T0 + (20 * 64 + 30) * 4), 0xff00ff00);
	expect("off the line", rd32(T0 + (20 * 64 + 1) * 4), 0);
	for (bad = 0, y = 2; y <= 20; y++) {
		int n = 0;

		for (x = 0; x < 64; x++)
			n += rd32(T0 + (y * 64 + x) * 4) != 0;
		bad += n < 1;
	}
	expect("line rows without a pixel", bad, 0);
	cl_begin();
	target(T0, 64, 32, GM2D_FMT_ARGB8888, 4);
	expect("pixel runs", draw(GM2D_DRAW_PIXEL, 0xffff0000, 5, 6, 0, 0), 0);
	expect("pixel", rd32(T0 + (6 * 64 + 5) * 4), 0xffff0000);

	/* UYVY: white is Y 235, U V 128 (BT.601) */
	memset(mem + T0, 0, 64 * 32 * 2);
	cl_begin();
	target(T0, 64, 32, GM2D_FMT_UYVY, 2);
	expect("fill UYVY runs", draw(GM2D_DRAW_FILL, 0xffffffff, 2, 1, 5, 1), 0);
	expect("fill UYVY pair", rd32(T0 + (1 * 64 + 2) * 2), 0xeb80eb80);
	expect("fill UYVY outside", rd32(T0 + (1 * 64 + 6) * 2), 0);

	/* clipping: a fill across the right edge stops there */
	memset(mem + T0, 0, 64 * 32 * 2);
	cl_begin();
	target(T0, 64, 32, GM2D_FMT_ARGB1555, 2);
	expect("clipped fill runs", draw(GM2D_DRAW_FILL, 0xffffffff, 60, 0, 70, 0), 0);
	expect("clipped fill last", rd16(T0 + 63 * 2), 0xFFFF);
	expect("clipped fill next row", rd16(T0 + 64 * 2), 0);
}

static void test_blit(void)
{
	static const struct { uint32_t rot; int dx, dy, w, h; const char *n; } r[] = {
		{ GM2D_ROT_90, 2, 19, 8, 16, "rotate 90 (anticlockwise)" },
		{ GM2D_ROT_180, 17, 11, 16, 8, "rotate 180" },
		{ GM2D_ROT_270, 9, 4, 8, 16, "rotate 270" },
		{ GM2D_ROT_MIRROR_X, 17, 4, 16, 8, "mirror left-right" },
		{ GM2D_ROT_MIRROR_Y, 2, 11, 16, 8, "mirror upside down" },
	};
	uint32_t i, x, y, bad;

	/* source ARGB8888 16 x 8, pixel (x, y) = 0xff000000 | y << 8 | x */
	for (y = 0; y < 8; y++)
		for (x = 0; x < 16; x++)
			wr32(S0 + (y * 16 + x) * 4, 0xff000000u | y << 8 | x);
	/* copy to ARGB8888 at (2,4) */
	memset(mem + T0, 0, 64 * 64 * 4);
	cl_begin();
	target(T0, 64, 64, GM2D_FMT_ARGB8888, 4);
	expect("copy ARGB8888 runs", blit(S0, 16, 8, 64, GM2D_FMT_ARGB8888, 0, 2, 4, 0, 0), 0);
	for (bad = 0, y = 0; y < 8; y++)
		for (x = 0; x < 16; x++)
			bad += rd32(T0 + ((4 + y) * 64 + 2 + x) * 4) != (0xff000000u | y << 8 | x);
	expect("copy ARGB8888 pixels wrong", bad, 0);
	expect("copy ARGB8888 outside", rd32(T0 + (4 * 64 + 18) * 4), 0);

	for (i = 0; i < sizeof(r) / sizeof(r[0]); i++) {
		memset(mem + T0, 0, 64 * 64 * 4);
		cl_begin();
		target(T0, 64, 64, GM2D_FMT_ARGB8888, 4);
		expect(r[i].n, blit(S0, 16, 8, 64, GM2D_FMT_ARGB8888, r[i].rot, r[i].dx, r[i].dy, 0, 0), 0);
		/* the source's (0,0) lands at the anchor; the result fills its box */
		expect("  anchor pixel", rd32(T0 + (r[i].dy * 64 + r[i].dx) * 4), 0xff000000);
		for (bad = 0, y = 0; y < 64; y++)
			for (x = 0; x < 64; x++) {
				int in = (int)x >= 2 && (int)x < 2 + r[i].w &&
					 (int)y >= 4 && (int)y < 4 + r[i].h;

				bad += (rd32(T0 + (y * 64 + x) * 4) != 0) != in;
			}
		expect("  pixels outside / missing", bad, 0);
	}
	/* rotate 90: source (15,0) at (2,4), (0,7) at (9,19) */
	memset(mem + T0, 0, 64 * 64 * 4);
	cl_begin();
	target(T0, 64, 64, GM2D_FMT_ARGB8888, 4);
	blit(S0, 16, 8, 64, GM2D_FMT_ARGB8888, GM2D_ROT_90, 2, 19, 0, 0);
	expect("rotate 90 source (15,0)", rd32(T0 + (4 * 64 + 2) * 4), 0xff00000f);
	expect("rotate 90 source (0,7)", rd32(T0 + (19 * 64 + 9) * 4), 0xff000700);

	/* ARGB1555 source to ARGB8888 target, scaled 2x */
	for (y = 0; y < 4; y++)
		for (x = 0; x < 4; x++)
			wr16(S1 + (y * 4 + x) * 2, (x + y) & 1 ? 0xFC00 : 0x801F);
	memset(mem + T0, 0, 64 * 64 * 4);
	cl_begin();
	target(T0, 64, 64, GM2D_FMT_ARGB8888, 4);
	expect("scale 2x ARGB1555 to ARGB8888 runs", blit(S1, 4, 4, 8, GM2D_FMT_ARGB1555, 0, 0, 0, 8, 8), 0);
	expect("scale (0,0) blue", rd32(T0), 0xff0000ff);
	expect("scale (1,1) blue", rd32(T0 + (1 * 64 + 1) * 4), 0xff0000ff);
	expect("scale (2,0) red", rd32(T0 + 2 * 4), 0xffff0000);
	expect("scale (7,7) blue", rd32(T0 + (7 * 64 + 7) * 4), 0xff0000ff);
	expect("scale (8,0) untouched", rd32(T0 + 8 * 4), 0);

	/* ARGB8888 to UYVY: black and white */
	wr32(S1, 0xff000000);
	wr32(S1 + 4, 0xffffffff);
	memset(mem + T0, 0, 64 * 2);
	cl_begin();
	target(T0, 64, 4, GM2D_FMT_UYVY, 2);
	expect("copy ARGB8888 to UYVY runs", blit(S1, 2, 1, 8, GM2D_FMT_ARGB8888, 0, 0, 0, 0, 0), 0);
	expect("UYVY black, white", rd32(T0), 0xeb801080);
}

/* ---- SSCA, through the GM2D's list ---- */

static void ssca_cmd(uint32_t reg, uint32_t val)
{
	cmd(GM2D_LL_SSCA + reg, val);
}

/* scale factor register for a down ratio, as libgm2d computes it */
static void ssca_scale(uint32_t iw, uint32_t ih, uint32_t ow, uint32_t oh)
{
	uint64_t h = ((uint64_t)(iw - 1) << 16) / (ow - 1);
	uint64_t v = ((uint64_t)(ih - 1) << 16) / (oh - 1);
	uint32_t ctl = 0, f = 0;

	if (ow > iw)
		ctl |= 1, f |= h & 0xFFFF;
	else
		ctl |= (uint32_t)((h >> 16) - 1) << 2, f |= h & 0xFFFF;
	if (oh > ih)
		ctl |= 2, f |= (uint32_t)(v & 0xFFFF) << 16;
	else
		ctl |= (uint32_t)((v >> 16) - 1) << 7, f |= (uint32_t)(v & 0xFFFF) << 16;
	ssca_cmd(0x30, 0);
	ssca_cmd(0x34, ctl);
	ssca_cmd(0x38, f);
}

static int ssca_job(uint32_t ifmt, uint32_t ioff, uint32_t iw, uint32_t ih, uint32_t ilofs,
		    uint32_t ofmt, uint32_t ooff, uint32_t ow, uint32_t oh, uint32_t olofs)
{
	cl_begin();
	cmd(GM2D_LL_WAIT_SSCA | GM2D_LL_NOP, 0);
	ssca_cmd(SSCA_CFG, 0x3ff01000u | ofmt << 4 | ifmt);
	ssca_cmd(SSCA_INTEN, 0);
	ssca_cmd(0x1C, iw);
	ssca_cmd(SSCA_IN_SIZE, ih << 16 | iw);
	ssca_cmd(SSCA_STRIPE, 0);
	ssca_cmd(SSCA_IN_LOFS, ilofs);
	ssca_cmd(SSCA_IN_ADDR, pa(ioff));
	ssca_scale(iw, ih, ow, oh);
	ssca_cmd(0x5C, 0xff80);
	ssca_cmd(0x60, 0xffffffff);
	ssca_cmd(SSCA_OUT_SIZE, oh << 16 | ow);
	ssca_cmd(0x68, 0xff00ff00);
	ssca_cmd(0x6C, 0x0000ff00);
	ssca_cmd(SSCA_OUT_LOFS, olofs);
	ssca_cmd(SSCA_OUT_ADDR, pa(ooff));
	ssca_cmd(0x90, 0xffffffff);
	ssca_cmd(0x94, 0x00100000);
	ssca_cmd(SSCA_CTRL, 2);
	cmd(GM2D_LL_WAIT_SSCA | GM2D_LL_NOP, 0);
	return cl_run();
}

static void test_ssca(void)
{
	uint32_t x, y, bad;

	expect("SSCA_SET_HW_CLK", xioctl(SSCA_SET_HW_CLK, 0), 0);
	/* Y8 64 x 32 -> 32 x 16: pixel (x, y) = x + 2 * y */
	for (y = 0; y < 32; y++)
		for (x = 0; x < 64; x++)
			mem[S0 + y * 64 + x] = (uint8_t)(x + 2 * y);
	memset(mem + T0, 0, 32 * 16);
	expect("SSCA Y8 2:1 runs", ssca_job(SSCA_FMT_Y8, S0, 64, 32, 64, SSCA_FMT_Y8, T0, 32, 16, 32), 0);
	for (bad = 0, y = 0; y < 16; y++)
		for (x = 0; x < 32; x++) {
			int d = mem[T0 + y * 32 + x] - (int)(2 * x + 4 * y);

			bad += d < -2 || d > 2;
		}
	expect("SSCA Y8 pixels off by more than 2", bad, 0);

	/* NV12 64 x 32 -> 32 x 16: Y as above, UV rows = (0x40 + y, 0xC0 - y) */
	for (y = 0; y < 16; y++)
		for (x = 0; x < 64; x += 2) {
			mem[S0 + 64 * 32 + y * 64 + x] = (uint8_t)(0x40 + y);
			mem[S0 + 64 * 32 + y * 64 + x + 1] = (uint8_t)(0xC0 - y);
		}
	memset(mem + T0, 0, 32 * 16 * 3 / 2);
	expect("SSCA NV12 2:1 runs", ssca_job(SSCA_FMT_420UV, S0, 64, 32, 64, SSCA_FMT_420UV, T0, 32, 16, 32), 0);
	expect("SSCA NV12 Y (4,4)", mem[T0 + 4 * 32 + 4], 24);
	expect("SSCA NV12 U row 0", mem[T0 + 32 * 16], 0x40);
	expect("SSCA NV12 V row 0", mem[T0 + 32 * 16 + 1], 0xC0);
	expect("SSCA NV12 U row 4", mem[T0 + 32 * 16 + 4 * 32], 0x40 + 8);

	/* UYVY 16 x 4 -> NV12 16 x 4 (no scaling ratio: 1:1) */
	for (y = 0; y < 4; y++)
		for (x = 0; x < 16; x += 2)
			wr32(S1 + y * 32 + x * 2, 0x10a02030u + y);	/* U 30+y, Y 20, V a0, Y 10 */
	memset(mem + T0, 0, 16 * 6);
	cl_begin();
	expect("SSCA UYVY to NV12 runs", ssca_job(SSCA_FMT_UYVY, S1, 16, 4, 32, SSCA_FMT_420UV, T0, 16, 4, 16), 0);
	expect("SSCA UYVY->NV12 Y0 Y1", rd16(T0), 0x1020);
	expect("SSCA UYVY->NV12 UV", rd16(T0 + 64), 0xa030);
}

static void test_abi(void)
{
	struct gm2d_hw_info h;
	void *p;
	int r;

	p = mmap(NULL, 0x5000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	expect("mmap of 0x5000 refused", p == MAP_FAILED, 1);
	if (p != MAP_FAILED)
		munmap(p, 0x5000);
	p = mmap(NULL, GM2D_MAP_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, GM2D_MAP_SIZE);
	expect("mmap of chip 1 refused", p == MAP_FAILED, 1);
	if (p != MAP_FAILED)
		munmap(p, GM2D_MAP_SIZE);
	expect("ID register", io[GM2D_IDREG / 4], GM2D_MAGIC);

	memset(&h, 0xAA, sizeof(h));
	expect("GM2D_GET_HW_INFO", xioctl(GM2D_GET_HW_INFO, (unsigned long)&h), 0);
	expect("  image_width_align", h.image_width_align, 2);
	expect("  image_line_offset", h.image_line_offset, 4);
	expect("  image_dst_argb8888_support", h.image_dst_argb8888_support, 1);
	memset(&h, 0xAA, sizeof(h));
	expect("SSCA_GET_HW_INFO", xioctl(SSCA_GET_HW_INFO, (unsigned long)&h), 0);
	expect("  ssca_input_max_width", h.ssca_input_max_width, 4096);
	expect("  ssca_image_line_offset_argb8888", h.ssca_image_line_offset_argb8888, 4);
	expect("  ssca_image_dst_argb1555_support", h.ssca_image_dst_argb1555_support, 1);
	expect("GET_HW_INFO bad pointer", xioctl(GM2D_GET_HW_INFO, 16), -EFAULT);

	expect("lock LL_CMD", xioctl(GM2D_GET_2D_LIB_LOCK, GM2D_LOCK_LL_CMD), 0);
	expect("lock FIRE_CMD", xioctl(GM2D_GET_2D_LIB_LOCK, GM2D_LOCK_FIRE_CMD), 0);
	expect("release FIRE_CMD", xioctl(GM2D_REL_2D_LIB_LOCK, GM2D_LOCK_FIRE_CMD), 0);
	expect("release LL_CMD", xioctl(GM2D_REL_2D_LIB_LOCK, GM2D_LOCK_LL_CMD), 0);
	r = xioctl(GM2D_GET_2D_LIB_LOCK, 3);
	expect("lock type 3 refused", r < 0, 1);

	expect("SSCA_GET_CLK_GATING (gating_en 0)", xioctl(SSCA_GET_CLK_GATING, 0), 0);
	expect("SSCA_SET_HW_CLK", xioctl(SSCA_SET_HW_CLK, 0), 0);
	expect("SSCA_DIS_HW_CLK", xioctl(SSCA_DIS_HW_CLK, 0), 0);
	expect("SSCA_SET_HW_CLK again", xioctl(SSCA_SET_HW_CLK, 0), 0);
	expect("GM2D_CHECK_IDLE", xioctl(GM2D_CHECK_IDLE, 0), 0);
	expect("GM2D_SET_BILINEAR_BUFFER", xioctl(GM2D_SET_BILINEAR_BUFFER, 0), 0);
	expect("GM2D_ARGB1555_TO_YUV422 refused", xioctl(GM2D_ARGB1555_TO_YUV422, 0), -EINVAL);

	sh->sw_ready = 0;
	expect("START_BLOCK empty", xioctl(GM2D_START_BLOCK, 0), -EINVAL);
	cl_begin();
	cmd(GM2D_LL_WAIT_GM2D | GM2D_LL_NOP, 0);
	cmd(GM2D_LL_WAIT_GM2D | GM2D_LL_WAIT_SSCA | GM2D_LL_NOP, 0);
	r = sh->sw_buffer;
	expect("START_BLOCK of a no-op list", cl_run(), 0);
	expect("  buffer switched", sh->sw_buffer, 1 - r);
	expect("  hw_running cleared", sh->hw_running, 0);
	expect("GM2D_RESET", xioctl(GM2D_RESET, 0), 0);
}

/* drops CAP_SYS_RAWIO from the effective set (root keeps the others) */
static int drop_rawio(void)
{
	struct __user_cap_header_struct h = { _LINUX_CAPABILITY_VERSION_3, 0 };
	struct __user_cap_data_struct d[2];

	if (syscall(SYS_capget, &h, d))
		return -1;
	d[CAP_SYS_RAWIO / 32].effective &= ~(1u << (CAP_SYS_RAWIO % 32));
	return (int)syscall(SYS_capset, &h, d);
}

/* the lists hold physical addresses: CAP_SYS_RAWIO, as /dev/mem */
static void test_rawio(void)
{
	void *p;

	if (drop_rawio()) {
		printf("cannot drop CAP_SYS_RAWIO, restriction not checked\n");
		return;
	}
	errno = 0;
	p = mmap(NULL, GM2D_MAP_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	expect("mmap without CAP_SYS_RAWIO refused", p == MAP_FAILED && errno == EPERM, 1);
	if (p != MAP_FAILED)
		munmap(p, GM2D_MAP_SIZE);
	cl_begin();
	cmd(GM2D_LL_WAIT_GM2D | GM2D_LL_NOP, 0);
	expect("START_BLOCK without CAP_SYS_RAWIO", cl_run(), -EPERM);
	expect("GM2D_CHECK_IDLE without it", xioctl(GM2D_CHECK_IDLE, 0), 0);
}

int main(int argc, char **argv)
{
	const char *what = "all";
	int i, mfd;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-b") && i + 1 < argc)
			base = strtoul(argv[++i], NULL, 0);
		else
			what = argv[i];
	}
	fd = open(GM2D_DEV_NODE, O_RDWR);
	if (fd < 0) {
		perror(GM2D_DEV_NODE);
		return 1;
	}
	sh = mmap(NULL, GM2D_MAP_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (sh == MAP_FAILED) {
		perror("mmap /dev/gm2d");
		return 1;
	}
	io = (volatile uint32_t *)((uint8_t *)sh + GM2D_SHARED_SIZE);
	if (!strcmp(what, "abi") || !strcmp(what, "all"))
		test_abi();
	if (!strcmp(what, "pixels") || !strcmp(what, "all")) {
		mfd = open("/dev/mem", O_RDWR | O_SYNC);
		if (mfd < 0) {
			perror("/dev/mem");
			return 1;
		}
		mem = mmap(NULL, MEM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, base);
		if (mem == MAP_FAILED) {
			perror("mmap /dev/mem");
			return 1;
		}
		test_draw();
		test_blit();
		test_ssca();
	}
	if (!strcmp(what, "abi") || !strcmp(what, "all"))
		test_rawio();	/* last: it drops CAP_SYS_RAWIO */
	printf("gm2d: %d failure(s)\n", fails);
	return fails ? 1 : 0;
}
